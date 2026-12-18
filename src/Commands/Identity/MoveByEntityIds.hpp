/**
 * @file MoveByEntityIds.hpp
 * @brief Command to move entities by explicit EntityIds and/or GroupId between same-type containers
 */

#ifndef MOVE_BY_ENTITY_IDS_COMMAND_HPP
#define MOVE_BY_ENTITY_IDS_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace commands {

struct MoveByEntityIdsParams {
    std::string source_key;
    std::string destination_key;
    std::optional<std::vector<std::uint64_t>> entity_ids;
    std::optional<std::uint64_t> group_id;
    bool convert_clock = false;
};

class MoveByEntityIds : public ICommand {
public:
    explicit MoveByEntityIds(MoveByEntityIdsParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    MoveByEntityIdsParams _params;
    EntityId _src_container_id{0};
    EntityId _dst_container_id{0};
    std::unordered_set<EntityId> _moved_ids;
    std::unordered_map<EntityId, TimeFrameIndex> _original_src_times_by_id;
    bool _executed{false};
};

}// namespace commands

#endif// MOVE_BY_ENTITY_IDS_COMMAND_HPP

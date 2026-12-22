/**
 * @file CopyByEntityIds.hpp
 * @brief Undoable command to copy discrete entities by explicit EntityIds and/or GroupId
 *
 * Copies selected elements from `source_key` into an existing same-type destination container
 * `destination_key` across all five discrete container families (`PointData`, `LineData`,
 * `MaskData`, `DigitalEventSeries`, `DigitalIntervalSeries`), minting fresh `EntityId`s in the
 * destination while leaving the source container untouched. Supports optional cross-clock
 * timestamp conversion (`convert_clock`), records `PiecewiseRunMap` `OpNode` provenance on both
 * `execute()` and `undo()`, and restores any pre-existing disjoint intervals absorbed during copy.
 *
 * @note Owns element-subset copying by `EntityId` or `GroupId`; ownership-preserving transfers
 *       belong to `MoveByEntityIds` and whole-container clones belong to `CloneData`.
 */

#ifndef COPY_BY_ENTITY_IDS_COMMAND_HPP
#define COPY_BY_ENTITY_IDS_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace commands {

struct CopyByEntityIdsParams {
    std::string source_key;
    std::string destination_key;
    std::optional<std::vector<std::uint64_t>> entity_ids;
    std::optional<std::uint64_t> group_id;
    bool convert_clock = false;
};

class CopyByEntityIds : public ICommand {
public:
    explicit CopyByEntityIds(CopyByEntityIdsParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    CopyByEntityIdsParams _params;
    EntityId _dst_container_id{0};
    std::unordered_set<EntityId> _minted_dst_ids;
    std::vector<TimeFrameInterval> _absorbed_dst_intervals;
    bool _executed{false};
};

}// namespace commands

#endif// COPY_BY_ENTITY_IDS_COMMAND_HPP

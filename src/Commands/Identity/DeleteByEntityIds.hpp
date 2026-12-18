/**
 * @file DeleteByEntityIds.hpp
 * @brief Command to delete discrete elements by explicit EntityIds and/or GroupId with undo support
 */

#ifndef DELETE_BY_ENTITY_IDS_COMMAND_HPP
#define DELETE_BY_ENTITY_IDS_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace commands {

struct DeleteByEntityIdsParams {
    std::string data_key;
    std::optional<std::vector<std::uint64_t>> entity_ids;
    std::optional<std::uint64_t> group_id;
};

class DeleteByEntityIds : public ICommand {
public:
    explicit DeleteByEntityIds(DeleteByEntityIdsParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    using SavedPoints = std::vector<std::pair<TimeFrameIndex, Point2D<float>>>;
    using SavedLines = std::vector<std::pair<TimeFrameIndex, Line2D>>;
    using SavedMasks = std::vector<std::pair<TimeFrameIndex, Mask2D>>;
    using SavedEvents = std::vector<TimeFrameIndex>;
    using SavedIntervals = std::vector<TimeFrameInterval>;

    using SavedElementsVariant = std::variant<
            std::monostate,
            SavedPoints,
            SavedLines,
            SavedMasks,
            SavedEvents,
            SavedIntervals>;

    DeleteByEntityIdsParams _params;
    EntityId _container_id{0};
    SavedElementsVariant _saved_elements{};
    bool _executed{false};
};

}// namespace commands

#endif// DELETE_BY_ENTITY_IDS_COMMAND_HPP

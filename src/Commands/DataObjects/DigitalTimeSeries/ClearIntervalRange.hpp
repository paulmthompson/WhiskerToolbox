/**
 * @file ClearIntervalRange.hpp
 * @brief Undoable command to carve an inclusive frame range out of a disjoint `DigitalIntervalSeries`.
 *
 * Removes interval coverage across `[start_frame, end_frame]` in storage `TimeFrameIndex`
 * coordinates by deleting all overlapping intervals in a single `deleteByEntityIdsWithReceipt()` call
 * and re-inserting at most two clipped boundary remainders (`[iv.start, start_frame - 1]` and
 * `[end_frame + 1, iv.end]`). Executes in O(N) / O(log N + K) with respect to interval count
 * rather than O(end_frame - start_frame), saves the K overlapping intervals for exact `undo()`,
 * and records a single `ProvenanceDag` `OpNode` per execution or undo.
 *
 * @note Requires `IntervalLayout::Disjoint` owning storage on `interval_key`. Deleting whole
 *       selected intervals by identifier belongs to `DeleteByEntityIds`.
 */

#ifndef CLEAR_INTERVAL_RANGE_COMMAND_HPP
#define CLEAR_INTERVAL_RANGE_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/interval_data.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace commands {

/**
 * @brief Parameters for the `ClearIntervalRange` command.
 */
struct ClearIntervalRangeParams {
    std::string interval_key;    ///< DataManager key of the disjoint `DigitalIntervalSeries`
    std::int64_t start_frame = 0;///< Inclusive start frame in `interval_key`'s `TimeFrame`
    std::int64_t end_frame = 0;  ///< Inclusive end frame in `interval_key`'s `TimeFrame`
};

/**
 * @brief Undoable range-carving command for disjoint `DigitalIntervalSeries`.
 */
class ClearIntervalRange : public ICommand {
public:
    explicit ClearIntervalRange(ClearIntervalRangeParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    ClearIntervalRangeParams _params;
    EntityId _container_id{0};
    std::vector<TimeFrameInterval> _previous_overlapping_intervals;
    bool _executed{false};
};

}// namespace commands

#endif// CLEAR_INTERVAL_RANGE_COMMAND_HPP

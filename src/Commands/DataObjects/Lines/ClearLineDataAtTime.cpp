/**
 * @file ClearLineDataAtTime.cpp
 * @brief Implementation of ClearLineDataAtTime command
 */

#include "ClearLineDataAtTime.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "Lines/Line_Data.hpp"

#include "Observer/Observer_Data.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

namespace commands {

namespace {

/// @brief Resolve `params.time` to physical `ClockTicks` using the active `TimeController` clock
///        when present, or the target container's own `TimeFrame` otherwise.
[[nodiscard]] ClockTicks resolveClockTicks(
        CommandContext const & ctx,
        ClearLineDataAtTimeParams const & params) {
    auto const time_index = TimeFrameIndex(params.time);

    if (ctx.time_controller != nullptr) {
        if (auto const tc_tf = ctx.time_controller->currentTimeFrame();
            tc_tf && tc_tf->getTotalFrameCount() > 0) {
            return tc_tf->getTimeAtIndex(time_index);
        }
    }

    auto const time_key = ctx.data_manager->getTimeKey(params.data_key);
    if (auto const time_frame = ctx.data_manager->getTime(time_key);
        time_frame && time_frame->getTotalFrameCount() > 0) {
        return time_frame->getTimeAtIndex(time_index);
    }

    return ClockTicks{params.time};
}

}// namespace

ClearLineDataAtTime::ClearLineDataAtTime(ClearLineDataAtTimeParams p)
    : _params(std::move(p)) {}

std::string ClearLineDataAtTime::commandName() const {
    return "ClearLineDataAtTime";
}

std::string ClearLineDataAtTime::toJson() const {
    return rfl::json::write(_params);
}

CommandResult ClearLineDataAtTime::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("ClearLineDataAtTime requires CommandContext::data_manager");
    }
    return detail::mutateContainerInPlace<LineData>(
            *ctx.data_manager,
            _params.data_key,
            Neuralyzer::Entity::Lineage::StepRecipe{
                    .operation_name = "ClearLineDataAtTime",
                    .params_json = toJson()},
            [&](LineData & line_data)
                    -> std::expected<
                            std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor>,
                            std::string> {
                ClockTicks const ticks = resolveClockTicks(ctx, _params);
                if (auto receipt = line_data.clearAtTimeWithReceipt(
                            ticks, NotifyObservers::Yes)) {
                    return std::move(receipt).toMappingDescriptor();
                }
                return std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor>{std::nullopt};
            });
}

}// namespace commands

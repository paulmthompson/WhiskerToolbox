/**
 * @file SetEventAtTime.cpp
 * @brief Implementation of SetEventAtTime command
 */

#include "SetEventAtTime.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

namespace commands {

SetEventAtTime::SetEventAtTime(SetEventAtTimeParams p)
    : _params(std::move(p)) {}

std::string SetEventAtTime::commandName() const {
    return "SetEventAtTime";
}

std::string SetEventAtTime::toJson() const {
    return rfl::json::write(_params);
}

CommandResult SetEventAtTime::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("SetEventAtTime requires CommandContext::data_manager");
    }
    using Neuralyzer::Entity::Lineage::MappingDescriptor;
    using Neuralyzer::Entity::Lineage::StepRecipe;

    return detail::mutateContainerInPlace<DigitalIntervalSeries>(
            *ctx.data_manager,
            _params.data_key,
            StepRecipe{.operation_name = "SetEventAtTime", .params_json = toJson()},
            [&](DigitalIntervalSeries & series)
                    -> std::expected<std::optional<MappingDescriptor>, std::string> {
                if (series.layout() != IntervalLayout::Disjoint) {
                    return std::unexpected(
                            "SetEventAtTime requires IntervalLayout::Disjoint on '" +
                            _params.data_key + "'");
                }
                auto const series_tf = series.getTimeFrame();
                ClockTicks const target_ticks =
                        (series_tf && series_tf->getTotalFrameCount() > 0)
                                ? series_tf->getTimeAtIndex(TimeFrameIndex(_params.time))
                                : ClockTicks{_params.time};
                auto const receipt = series.setEventAtTime(target_ticks, _params.event);
                if (!receipt.changed) {
                    return std::optional<MappingDescriptor>{std::nullopt};
                }
                return std::optional<MappingDescriptor>{receipt.toMappingDescriptor()};
            });
}

}// namespace commands

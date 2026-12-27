/**
 * @file FlipEventAtTime.cpp
 * @brief Implementation of FlipEventAtTime command
 */

#include "FlipEventAtTime.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

namespace commands {

FlipEventAtTime::FlipEventAtTime(FlipEventAtTimeParams p)
    : _params(std::move(p)) {}

std::string FlipEventAtTime::commandName() const {
    return "FlipEventAtTime";
}

std::string FlipEventAtTime::toJson() const {
    return rfl::json::write(_params);
}

CommandResult FlipEventAtTime::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("FlipEventAtTime requires CommandContext::data_manager");
    }
    using Neuralyzer::Entity::Lineage::MappingDescriptor;
    using Neuralyzer::Entity::Lineage::StepRecipe;

    return detail::mutateContainerInPlace<DigitalIntervalSeries>(
            *ctx.data_manager,
            _params.data_key,
            StepRecipe{.operation_name = "FlipEventAtTime", .params_json = toJson()},
            [&](DigitalIntervalSeries & series)
                    -> std::expected<std::optional<MappingDescriptor>, std::string> {
                if (series.layout() != IntervalLayout::Disjoint) {
                    return std::unexpected(
                            "FlipEventAtTime requires IntervalLayout::Disjoint on '" +
                            _params.data_key + "'");
                }
                TimeFrameIndex const target_frame(_params.time);
                auto const [lo, hi] =
                        series.getStoredOverlappingRange(target_frame, target_frame);
                bool const had_interval = (lo < hi);
                auto const series_tf = series.getTimeFrame();
                ClockTicks const target_ticks =
                        (series_tf && series_tf->getTotalFrameCount() > 0)
                                ? series_tf->getTimeAtIndex(target_frame)
                                : ClockTicks{_params.time};
                auto const receipt = series.setEventAtTime(target_ticks, !had_interval);
                if (!receipt.changed) {
                    return std::optional<MappingDescriptor>{std::nullopt};
                }
                return std::optional<MappingDescriptor>{receipt.toMappingDescriptor()};
            });
}

}// namespace commands

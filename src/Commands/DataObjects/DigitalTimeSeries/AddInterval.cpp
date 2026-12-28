/**
 * @file AddInterval.cpp
 * @brief Implementation of the AddInterval command
 */

#include "AddInterval.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <rfl/json.hpp>

namespace commands {

namespace {

[[nodiscard]] ClockTicksInterval resolveIntervalToTicks(
        DigitalIntervalSeries const & series,
        int64_t const start_frame,
        int64_t const end_frame) {
    if (auto const tf = series.getTimeFrame();
        tf && tf->getTotalFrameCount() > 0) {
        return ClockTicksInterval{
                tf->getTimeAtIndex(TimeFrameIndex(start_frame)),
                tf->getTimeAtIndex(TimeFrameIndex(end_frame))};
    }
    return ClockTicksInterval{ClockTicks{start_frame}, ClockTicks{end_frame}};
}

}// namespace

AddInterval::AddInterval(AddIntervalParams p)
    : _params(std::move(p)) {}

std::string AddInterval::commandName() const { return "AddInterval"; }

std::string AddInterval::toJson() const { return rfl::json::write(_params); }

CommandResult AddInterval::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("AddInterval requires CommandContext::data_manager");
    }
    if (_params.interval_key.empty()) {
        return CommandResult::error("AddInterval requires a non-empty interval_key");
    }
    if (_params.start_frame > _params.end_frame) {
        return CommandResult::error("AddInterval requires start_frame <= end_frame");
    }
    if (ctx.data_manager->hasData(_params.interval_key) &&
        ctx.data_manager->getType(_params.interval_key) != DM_DataType::DigitalInterval) {
        return CommandResult::error(
                "AddInterval: key '" + _params.interval_key +
                "' already exists with a non-DigitalIntervalSeries type");
    }

    auto series = ctx.data_manager->getData<DigitalIntervalSeries>(_params.interval_key);
    if (!series) {
        if (!_params.create_if_missing) {
            return CommandResult::error(
                    "Interval series '" + _params.interval_key + "' not found");
        }
        TimeKey target_time_key("time");
        if (!ctx.data_manager->hasTime(target_time_key)) {
            auto const time_keys = ctx.data_manager->getTimeFrameKeys();
            if (time_keys.empty()) {
                return CommandResult::error("AddInterval: no TimeFrame registered in DataManager");
            }
            target_time_key = time_keys.front();
        }
        CommandGuard const guard;
        ctx.data_manager->setData<DigitalIntervalSeries>(_params.interval_key, target_time_key);
        series = ctx.data_manager->getData<DigitalIntervalSeries>(_params.interval_key);
        if (!series) {
            return CommandResult::error(
                    "AddInterval: failed to create interval series '" + _params.interval_key + "'");
        }
        static_cast<void>(series->addEvent(
                resolveIntervalToTicks(*series, _params.start_frame, _params.end_frame)));
        return CommandResult::ok({_params.interval_key});
    }

    using Neuralyzer::Entity::Lineage::MappingDescriptor;
    using Neuralyzer::Entity::Lineage::StepRecipe;

    return detail::mutateContainerInPlace<DigitalIntervalSeries>(
            *ctx.data_manager,
            _params.interval_key,
            StepRecipe{.operation_name = "AddInterval", .params_json = toJson()},
            [&](DigitalIntervalSeries & target)
                    -> std::expected<std::optional<MappingDescriptor>, std::string> {
                auto const receipt = target.addEvent(
                        resolveIntervalToTicks(target, _params.start_frame, _params.end_frame));
                if (!receipt.changed) {
                    return std::optional<MappingDescriptor>{std::nullopt};
                }
                return std::optional<MappingDescriptor>{receipt.toMappingDescriptor()};
            });
}

}// namespace commands

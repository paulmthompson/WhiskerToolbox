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
#include "TimeFrame/TimeFrameIndex.hpp"

#include <rfl/json.hpp>

namespace commands {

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
    bool const existed_before = (series != nullptr);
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
        ctx.data_manager->setData<DigitalIntervalSeries>(_params.interval_key, target_time_key);
        series = ctx.data_manager->getData<DigitalIntervalSeries>(_params.interval_key);
        if (!series) {
            return CommandResult::error(
                    "AddInterval: failed to create interval series '" + _params.interval_key + "'");
        }
    }

    if (series->isView() || series->isLazy()) {
        return CommandResult::error(
                "AddInterval: cannot mutate view or lazy DigitalIntervalSeries '" +
                _params.interval_key + "'");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.interval_key);
    VersionedEntityId const before_vid =
            existed_before ? detail::snapshotContainerVersion(*ctx.data_manager, cid)
                           : VersionedEntityId{};
    std::vector<TimeFrameInterval> const before_ivs =
            existed_before ? detail::snapshotStoredIntervals(*series)
                           : std::vector<TimeFrameInterval>{};
    std::vector<EntityId> const before_ids =
            existed_before ? detail::snapshotOrderedDiscreteIds(DataTypeVariant{series})
                           : std::vector<EntityId>{};

    series->addEvent(
            TimeFrameIndex(_params.start_frame),
            TimeFrameIndex(_params.end_frame));

    if (existed_before) {
        static_cast<void>(detail::commitIntervalMutationOpNode(
                *ctx.data_manager,
                before_vid,
                before_ivs,
                before_ids,
                *series,
                "AddInterval",
                toJson()));
    }

    return CommandResult::ok({_params.interval_key});
}

}// namespace commands

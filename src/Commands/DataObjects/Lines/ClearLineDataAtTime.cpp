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

/// @brief Build a time index and frame for `clearAtTime` timeframe conversion.
[[nodiscard]] TimeIndexAndFrame makeTimeIndexAndFrame(
        CommandContext const & ctx,
        ClearLineDataAtTimeParams const & params) {
    auto const time_index = TimeFrameIndex(params.time);

    if (ctx.time_controller != nullptr) {
        return TimeIndexAndFrame(time_index, ctx.time_controller->currentTimeFrame().get());
    }

    auto const time_key = ctx.data_manager->getTimeKey(params.data_key);
    auto const time_frame = ctx.data_manager->getTime(time_key);
    return TimeIndexAndFrame(time_index, time_frame.get());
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
    if (_params.data_key.empty()) {
        return CommandResult::error("ClearLineDataAtTime requires a non-empty data_key");
    }

    auto line_data = ctx.data_manager->getData<LineData>(_params.data_key);
    if (!line_data) {
        return CommandResult::error(
                "ClearLineDataAtTime: no LineData at key '" + _params.data_key + "'");
    }
    if (!line_data->isStorageContiguous() || line_data->isLazy()) {
        return CommandResult::error(
                "ClearLineDataAtTime: cannot clear view or lazy LineData '" + _params.data_key + "'");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    VersionedEntityId const before_vid = detail::snapshotContainerVersion(*ctx.data_manager, cid);
    std::vector<EntityId> const before_ids =
            detail::snapshotOrderedDiscreteIds(DataTypeVariant{line_data});

    auto const time_index_and_frame = makeTimeIndexAndFrame(ctx, _params);
    static_cast<void>(line_data->clearAtTime(time_index_and_frame, NotifyObservers::Yes));
    static_cast<void>(detail::commitSurvivorDeletionOpNode(
            *ctx.data_manager, before_vid, before_ids, "ClearLineDataAtTime", toJson()));

    return CommandResult::ok({_params.data_key});
}

}// namespace commands

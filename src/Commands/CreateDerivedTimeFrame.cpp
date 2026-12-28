/**
 * @file CreateDerivedTimeFrame.cpp
 * @brief Implementation of the CreateDerivedTimeFrame command.
 */

#include "CreateDerivedTimeFrame.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DerivedTimeFrame.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>
#include <utility>

namespace commands {

CreateDerivedTimeFrame::CreateDerivedTimeFrame(CreateDerivedTimeFrameParams p)
    : _params(std::move(p)) {}

std::string CreateDerivedTimeFrame::commandName() const {
    return "CreateDerivedTimeFrame";
}

std::string CreateDerivedTimeFrame::toJson() const {
    return rfl::json::write(_params);
}

CommandResult CreateDerivedTimeFrame::execute(CommandContext const & ctx) {
    _executed = false;
    _output_clock_id = EntityId{0};
    _previous_tf.reset();
    _previous_origin = ContainerOrigin::ManualInMemory;
    _previous_file_origin.reset();

    if (!ctx.data_manager) {
        return CommandResult::error("CreateDerivedTimeFrame requires CommandContext::data_manager");
    }
    if (_params.output_time_key.empty()) {
        return CommandResult::error(
                "CreateDerivedTimeFrame requires a non-empty output_time_key");
    }
    if (_params.source_time_key.empty()) {
        return CommandResult::error(
                "CreateDerivedTimeFrame requires a non-empty source_time_key");
    }
    if (_params.source_series_key.empty()) {
        return CommandResult::error(
                "CreateDerivedTimeFrame requires a non-empty source_series_key");
    }

    bool const is_interval =
            (_params.source_type == "interval" || _params.source_type == "interval_series");
    bool const is_event =
            (_params.source_type == "event" || _params.source_type == "event_series");
    if (!is_interval && !is_event) {
        return CommandResult::error(
                "CreateDerivedTimeFrame: unsupported source_type '" + _params.source_type +
                "' (expected 'interval', 'interval_series', 'event', or 'event_series')");
    }

    if (_params.edge.has_value() && !_params.edge->empty() &&
        *_params.edge != "start" && *_params.edge != "end") {
        return CommandResult::error(
                "CreateDerivedTimeFrame: edge must be 'start' or 'end', got '" +
                *_params.edge + "'");
    }

    TimeKey const out_key(_params.output_time_key);
    bool const allow_overwrite = _params.overwrite.value_or(true);
    if (ctx.data_manager->hasTime(out_key) && !allow_overwrite) {
        return CommandResult::error(
                "CreateDerivedTimeFrame: TimeFrame '" + _params.output_time_key +
                "' already exists and overwrite is false");
    }

    TimeKey const src_time_key(_params.source_time_key);
    auto const source_tf = ctx.data_manager->getTime(src_time_key);
    if (!source_tf) {
        return CommandResult::error(
                "CreateDerivedTimeFrame: source TimeFrame '" + _params.source_time_key +
                "' not found");
    }

    EntityId const src_clk_id = ctx.data_manager->resolveTimeKey(src_time_key);
    EntityId const src_data_id = ctx.data_manager->resolveDataKey(_params.source_series_key);
    if (!src_data_id.isValid()) {
        return CommandResult::error(
                "CreateDerivedTimeFrame: source series '" + _params.source_series_key +
                "' not found");
    }

    std::shared_ptr<TimeFrame> derived_tf;
    if (is_interval) {
        auto const intervals =
                ctx.data_manager->getData<DigitalIntervalSeries>(_params.source_series_key);
        if (!intervals) {
            return CommandResult::error(
                    "CreateDerivedTimeFrame: key '" + _params.source_series_key +
                    "' is not a DigitalIntervalSeries");
        }
        DerivedTimeFrameFromIntervalsOptions opts;
        opts.source_timeframe = source_tf;
        opts.interval_series = intervals;
        opts.edge = (_params.edge.value_or("start") == "end") ? IntervalEdge::END
                                                              : IntervalEdge::START;
        derived_tf = createDerivedTimeFrame(opts);
    } else {
        auto const events =
                ctx.data_manager->getData<DigitalEventSeries>(_params.source_series_key);
        if (!events) {
            return CommandResult::error(
                    "CreateDerivedTimeFrame: key '" + _params.source_series_key +
                    "' is not a DigitalEventSeries");
        }
        DerivedTimeFrameFromEventsOptions opts;
        opts.source_timeframe = source_tf;
        opts.event_series = events;
        derived_tf = createDerivedTimeFrame(opts);
    }

    if (!derived_tf) {
        return CommandResult::error(
                "CreateDerivedTimeFrame: failed to derive TimeFrame from '" +
                _params.source_series_key + "' using clock '" + _params.source_time_key + "'");
    }

    // Snapshot upstream versions BEFORE setTime in case output_time_key == source_time_key
    VersionedEntityId const src_clk_vid =
            detail::snapshotClockVersion(*ctx.data_manager, src_clk_id);
    VersionedEntityId const src_data_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, src_data_id);

    EntityId const prev_out_clk_id = ctx.data_manager->resolveTimeKey(out_key);
    _previous_tf = ctx.data_manager->getTime(out_key);
    if (prev_out_clk_id.isValid() && ctx.data_manager->getEntityRegistry() != nullptr) {
        auto const * reg = ctx.data_manager->getEntityRegistry();
        _previous_origin =
                reg->containerOrigin(prev_out_clk_id).value_or(ContainerOrigin::ManualInMemory);
        _previous_file_origin = reg->fileOrigin(prev_out_clk_id);
    }

    if (!ctx.data_manager->setTime(
                out_key, std::move(derived_tf), allow_overwrite, ContainerOrigin::Derived)) {
        _previous_tf.reset();
        _previous_file_origin.reset();
        return CommandResult::error(
                "CreateDerivedTimeFrame: failed to register TimeFrame '" +
                _params.output_time_key + "'");
    }

    _output_clock_id = ctx.data_manager->resolveTimeKey(out_key);
    VersionedEntityId const out_clk_vid =
            detail::snapshotClockVersion(*ctx.data_manager, _output_clock_id);
    if (EntityRegistry * reg = ctx.data_manager->getEntityRegistry();
        reg != nullptr && src_clk_vid.isValid() && src_data_vid.isValid() &&
        out_clk_vid.isValid() && src_clk_vid != out_clk_vid) {
        using namespace Neuralyzer::Entity::Lineage;
        static_cast<void>(reg->commitOpNode(OpNode{
                .inputs =
                        {OpInputEdge{
                                 .source = src_clk_vid,
                                 .kind = OpInputKind::TimeFrameClock,
                                 .input_slot_idx = 0U},
                         OpInputEdge{
                                 .source = src_data_vid,
                                 .kind = OpInputKind::DataContainer,
                                 .input_slot_idx = 1U}},
                .outputs =
                        {OpOutputEdge{
                                .target = out_clk_vid,
                                .mapping =
                                        TimeGroupedMapping{
                                                .kind = TimeGroupKind::OneToAllByTime,
                                                .retained_src_frame_rle = {}},
                                .stencil = PointwiseCoupling{},
                                .mapping_input_slot = 1U}},
                .steps = {StepRecipe{
                        .operation_name = "CreateDerivedTimeFrame",
                        .params_json = toJson()}}}));
    }

    _executed = true;
    return CommandResult::ok({_params.output_time_key});
}

CommandResult CreateDerivedTimeFrame::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                "CreateDerivedTimeFrame::undo requires CommandContext::data_manager");
    }
    if (!_executed) {
        return CommandResult::error("CreateDerivedTimeFrame was not executed successfully");
    }

    auto * reg = ctx.data_manager->getEntityRegistry();
    std::string live_tk = _params.output_time_key;
    if (_output_clock_id.isValid() && ctx.data_manager->hasTime(_output_clock_id) &&
        reg != nullptr) {
        std::string const resolved_name = reg->containerName(_output_clock_id);
        if (!resolved_name.empty()) {
            live_tk = resolved_name;
        }
    }

    TimeKey const key(live_tk);
    if (_previous_tf) {
        ctx.data_manager->setTime(
                key, std::move(_previous_tf), /*overwrite=*/true, _previous_origin);
        EntityId const restored_clk = ctx.data_manager->resolveTimeKey(key);
        if (reg != nullptr && restored_clk.isValid() && _previous_file_origin.has_value()) {
            reg->setFileOrigin(restored_clk, std::move(*_previous_file_origin));
        }
    } else if (_output_clock_id.isValid() && ctx.data_manager->hasTime(_output_clock_id)) {
        ctx.data_manager->removeTime(_output_clock_id);
    } else {
        ctx.data_manager->removeTime(key);
    }

    _output_clock_id = EntityId{0};
    _previous_tf.reset();
    _previous_file_origin.reset();
    _executed = false;
    return CommandResult::ok({std::move(live_tk)});
}

}// namespace commands

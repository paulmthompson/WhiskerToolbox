/**
 * @file CreateMaxValueTimeFrame.cpp
 * @brief Implementation of the CreateMaxValueTimeFrame command (zero DataObject header dependencies).
 */

#include "CreateMaxValueTimeFrame.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DerivedTimeFrame.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <limits>
#include <rfl/json.hpp>
#include <utility>

namespace commands {

CreateMaxValueTimeFrame::CreateMaxValueTimeFrame(CreateMaxValueTimeFrameParams p)
    : _params(std::move(p)) {}

std::string CreateMaxValueTimeFrame::commandName() const {
    return "CreateMaxValueTimeFrame";
}

std::string CreateMaxValueTimeFrame::toJson() const {
    return rfl::json::write(_params);
}

CommandResult CreateMaxValueTimeFrame::execute(CommandContext const & ctx) {
    _executed = false;
    _output_clock_id = EntityId{0};
    _previous_tf.reset();
    _previous_origin = ContainerOrigin::ManualInMemory;
    _previous_file_origin.reset();

    if (!ctx.data_manager) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame requires CommandContext::data_manager");
    }
    if (_params.output_time_key.empty()) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame requires a non-empty output_time_key");
    }
    if (_params.source_data_key.empty()) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame requires a non-empty source_data_key");
    }

    TimeKey const out_key(_params.output_time_key);
    bool const allow_overwrite = _params.overwrite.value_or(true);
    if (ctx.data_manager->hasTime(out_key) && !allow_overwrite) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: TimeFrame '" + _params.output_time_key +
                "' already exists and overwrite is false");
    }

    EntityId const src_cid = ctx.data_manager->resolveDataKey(_params.source_data_key);
    if (!src_cid.isValid()) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: source data '" + _params.source_data_key +
                "' not found in DataManager");
    }

    auto const bounds_opt = ctx.data_manager->getStorageTimeBounds(src_cid);
    if (!bounds_opt.has_value()) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: source data '" + _params.source_data_key +
                "' is empty or has no storage TimeFrameIndex bounds");
    }

    std::int64_t const max_index = bounds_opt->index_bounds.end.getValue();
    std::int64_t const start_val = _params.start_value.value_or(0);
    if (max_index < 0) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: max storage index (" + std::to_string(max_index) +
                ") on '" + _params.source_data_key + "' is negative");
    }
    if (max_index < start_val) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: start_value (" + std::to_string(start_val) +
                ") exceeds max storage index (" + std::to_string(max_index) + ") on '" +
                _params.source_data_key + "'");
    }

    // Overflow-safe count = max_index - start_val + 1
    if (start_val < 0 &&
        max_index > std::numeric_limits<std::int64_t>::max() + start_val - 1) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: frame count overflows int64_t");
    }
    std::int64_t const count = (max_index - start_val) + 1;

    LinearTimeFrameOptions linear_opts;
    linear_opts.count = count;
    linear_opts.start_tick = start_val;
    linear_opts.step_ticks = 1;

    auto tf = createLinearTimeFrame(linear_opts);
    if (!tf) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame: failed to synthesize TimeFrame of length " +
                std::to_string(count) + " from '" + _params.source_data_key + "'");
    }

    VersionedEntityId const src_data_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, src_cid);

    EntityId const prev_out_clk_id = ctx.data_manager->resolveTimeKey(out_key);
    _previous_tf = ctx.data_manager->getTime(out_key);
    if (prev_out_clk_id.isValid() && ctx.data_manager->getEntityRegistry() != nullptr) {
        auto const * reg = ctx.data_manager->getEntityRegistry();
        _previous_origin =
                reg->containerOrigin(prev_out_clk_id).value_or(ContainerOrigin::ManualInMemory);
        _previous_file_origin = reg->fileOrigin(prev_out_clk_id);
    }

    if (!ctx.data_manager->setTime(
                out_key, std::move(tf), allow_overwrite, ContainerOrigin::Derived)) {
        _previous_tf.reset();
        _previous_file_origin.reset();
        return CommandResult::error(
                "CreateMaxValueTimeFrame: failed to register TimeFrame '" +
                _params.output_time_key + "'");
    }

    _output_clock_id = ctx.data_manager->resolveTimeKey(out_key);
    VersionedEntityId const out_clk_vid =
            detail::snapshotClockVersion(*ctx.data_manager, _output_clock_id);
    if (EntityRegistry * reg = ctx.data_manager->getEntityRegistry();
        reg != nullptr && src_data_vid.isValid() && out_clk_vid.isValid()) {
        using namespace Neuralyzer::Entity::Lineage;
        static_cast<void>(reg->commitOpNode(OpNode{
                .inputs =
                        {OpInputEdge{
                                .source = src_data_vid,
                                .kind = OpInputKind::DataContainer,
                                .input_slot_idx = 0U}},
                .outputs =
                        {OpOutputEdge{
                                .target = out_clk_vid,
                                .mapping =
                                        TimeGroupedMapping{
                                                .kind = TimeGroupKind::OneToAllByTime,
                                                .retained_src_frame_rle = {}},
                                .stencil = PointwiseCoupling{},
                                .mapping_input_slot = 0U}},
                .steps = {StepRecipe{
                        .operation_name = "CreateMaxValueTimeFrame",
                        .params_json = toJson()}}}));
    }

    _executed = true;
    return CommandResult::ok({_params.output_time_key});
}

CommandResult CreateMaxValueTimeFrame::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                "CreateMaxValueTimeFrame::undo requires CommandContext::data_manager");
    }
    if (!_executed) {
        return CommandResult::error("CreateMaxValueTimeFrame was not executed successfully");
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

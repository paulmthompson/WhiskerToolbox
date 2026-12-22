/**
 * @file UpsampleTimeFrame.cpp
 * @brief Implementation of UpsampleTimeFrame command
 */

#include "UpsampleTimeFrame.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DerivedTimeFrame.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"

#include <limits>
#include <rfl/json.hpp>

namespace commands {

UpsampleTimeFrame::UpsampleTimeFrame(UpsampleTimeFrameParams p)
    : _params(std::move(p)) {}

std::string UpsampleTimeFrame::commandName() const {
    return "UpsampleTimeFrame";
}

std::string UpsampleTimeFrame::toJson() const {
    return rfl::json::write(_params);
}

CommandResult UpsampleTimeFrame::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("UpsampleTimeFrame requires CommandContext::data_manager");
    }
    if (_params.source_time_key.empty()) {
        return CommandResult::error("UpsampleTimeFrame requires a non-empty source_time_key");
    }
    if (_params.output_time_key.empty()) {
        return CommandResult::error("UpsampleTimeFrame requires a non-empty output_time_key");
    }

    auto const factor = _params.upsampling_factor;
    if (factor <= 0 || factor > static_cast<int64_t>(std::numeric_limits<int>::max())) {
        return CommandResult::error(
                "UpsampleTimeFrame requires upsampling_factor > 0, got " +
                std::to_string(factor));
    }

    auto const source_tf = ctx.data_manager->getTime(TimeKey(_params.source_time_key));
    if (!source_tf) {
        return CommandResult::error(
                "Source TimeFrame '" + _params.source_time_key + "' not found");
    }

    EntityId const src_clk_id = ctx.data_manager->resolveTimeKey(TimeKey(_params.source_time_key));
    VersionedEntityId const src_clk_vid =
            detail::snapshotClockVersion(*ctx.data_manager, src_clk_id);

    DerivedTimeFrameFromUpsamplingOptions opts;
    opts.source_timeframe = source_tf;
    opts.upsampling_factor = static_cast<int>(factor);

    auto const result = createUpsampledTimeFrame(opts);
    if (!result) {
        return CommandResult::error(
                "Failed to create upsampled TimeFrame from '" + _params.source_time_key + "'");
    }

    if (!ctx.data_manager->setTime(
                TimeKey(_params.output_time_key),
                result,
                _params.overwrite,
                ContainerOrigin::Derived)) {
        return CommandResult::error(
                "Failed to register TimeFrame '" + _params.output_time_key +
                "' (key may already exist; set overwrite=true to replace)");
    }

    EntityId const out_clk_id = ctx.data_manager->resolveTimeKey(TimeKey(_params.output_time_key));
    VersionedEntityId const out_clk_vid =
            detail::snapshotClockVersion(*ctx.data_manager, out_clk_id);
    if (EntityRegistry * reg = ctx.data_manager->getEntityRegistry();
        reg != nullptr && src_clk_vid.isValid() && out_clk_vid.isValid() &&
        src_clk_vid != out_clk_vid) {
        using namespace Neuralyzer::Entity::Lineage;
        static_cast<void>(reg->commitOpNode(OpNode{
                .inputs = {OpInputEdge{
                        .source = src_clk_vid,
                        .kind = OpInputKind::TimeFrameClock,
                        .input_slot_idx = 0U}},
                .outputs = {OpOutputEdge{
                        .target = out_clk_vid,
                        .mapping = TimeGroupedMapping{
                                .kind = TimeGroupKind::OneToAllByTime,
                                .retained_src_frame_rle = {}},
                        .stencil = PointwiseCoupling{},
                        .mapping_input_slot = 0U}},
                .steps = {StepRecipe{.operation_name = "UpsampleTimeFrame", .params_json = toJson()}}}));
    }

    return CommandResult::ok({_params.output_time_key});
}

}// namespace commands

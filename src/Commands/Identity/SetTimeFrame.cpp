/**
 * @file SetTimeFrame.cpp
 * @brief Implementation of the SetTimeFrame command
 */

#include "SetTimeFrame.hpp"

#include "CommandProvenanceHelpers.hpp"
#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <rfl/json.hpp>

namespace commands {

namespace {

void commitClockRebindOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        EntityId target_clock_id,
        std::size_t elem_count,
        std::string const & operation_name,
        std::string const & params_json) {
    using namespace Neuralyzer::Entity::Lineage;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr || !before_vid.isValid()) {
        return;
    }
    VersionedEntityId const after_vid = detail::snapshotContainerVersion(dm, before_vid.id);
    if (!after_vid.isValid() || after_vid.version <= before_vid.version) {
        return;
    }
    std::vector<OpInputEdge> inputs{OpInputEdge{
            .source = before_vid,
            .kind = OpInputKind::DataContainer,
            .input_slot_idx = 0U}};
    if (VersionedEntityId const clk_vid = detail::snapshotClockVersion(dm, target_clock_id);
        clk_vid.isValid()) {
        inputs.push_back(OpInputEdge{
                .source = clk_vid,
                .kind = OpInputKind::TimeFrameClock,
                .input_slot_idx = 0U});
    }
    static_cast<void>(reg->commitOpNode(OpNode{
            .inputs = std::move(inputs),
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = AffineBijection1To1{.element_count = elem_count, .src_offset = 0},
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{
                    .operation_name = operation_name,
                    .params_json = params_json}}}));
}

}// namespace

SetTimeFrame::SetTimeFrame(SetTimeFrameParams p)
    : _params(std::move(p)) {}

std::string SetTimeFrame::commandName() const { return "SetTimeFrame"; }

std::string SetTimeFrame::toJson() const { return rfl::json::write(_params); }

bool SetTimeFrame::isUndoable() const { return true; }

CommandResult SetTimeFrame::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    if (_params.data_key.empty() || _params.time_key.empty()) {
        return CommandResult::error("data_key and time_key must be non-empty");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.data_key + "' not found in DataManager");
    }

    EntityId const new_clock_id = ctx.data_manager->resolveTimeKey(TimeKey(_params.time_key));
    if (!new_clock_id.isValid()) {
        return CommandResult::error(
                "TimeFrame key '" + _params.time_key + "' not found in DataManager");
    }

    VersionedEntityId const before_vid = detail::snapshotContainerVersion(*ctx.data_manager, cid);
    auto const var_opt = ctx.data_manager->getDataVariant(cid);
    std::size_t const elem_count =
            var_opt.has_value() ? detail::countContainerElementsOrRows(*var_opt) : 0U;

    EntityId const prev_clock_id = ctx.data_manager->getClockId(cid);
    if (!ctx.data_manager->setTimeKey(cid, new_clock_id)) {
        return CommandResult::error(
                "Failed to rebind TimeFrame for '" + _params.data_key + "'");
    }

    commitClockRebindOpNode(
            *ctx.data_manager, before_vid, new_clock_id, elem_count, "SetTimeFrame", toJson());

    _container_id = cid;
    _previous_clock_id = prev_clock_id;
    _executed = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult SetTimeFrame::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("SetTimeFrame::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.data_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Target container '" + _params.data_key + "' not found during undo");
    }
    if (!_previous_clock_id.isValid() || !ctx.data_manager->hasTime(_previous_clock_id)) {
        return CommandResult::error("Previous TimeFrame clock not found during undo");
    }

    VersionedEntityId const before_vid =
            detail::snapshotContainerVersion(*ctx.data_manager, target_cid);
    auto const var_opt = ctx.data_manager->getDataVariant(target_cid);
    std::size_t const elem_count =
            var_opt.has_value() ? detail::countContainerElementsOrRows(*var_opt) : 0U;

    if (!ctx.data_manager->setTimeKey(target_cid, _previous_clock_id)) {
        return CommandResult::error(
                "Failed to restore previous TimeFrame for '" + _params.data_key + "'");
    }

    commitClockRebindOpNode(
            *ctx.data_manager,
            before_vid,
            _previous_clock_id,
            elem_count,
            "Undo(SetTimeFrame)",
            toJson());

    _executed = false;
    return CommandResult::ok({_params.data_key});
}

}// namespace commands

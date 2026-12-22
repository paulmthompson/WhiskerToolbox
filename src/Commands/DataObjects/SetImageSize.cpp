/**
 * @file SetImageSize.cpp
 * @brief Implementation of the metadata-only, undoable `SetImageSize` command.
 */

#include "SetImageSize.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "DataManager/DataManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include <rfl/json.hpp>

#include <utility>

namespace commands {

namespace {

void commitImageSizeMetadataOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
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
    static_cast<void>(reg->commitOpNode(OpNode{
            .inputs = {OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}},
            .outputs = {OpOutputEdge{
                    .target = after_vid,
                    .mapping = AffineBijection1To1{
                            .element_count = elem_count,
                            .src_offset = 0},
                    .stencil = PointwiseCoupling{},
                    .mapping_input_slot = 0U}},
            .steps = {StepRecipe{.operation_name = operation_name, .params_json = params_json}}}));
}

template<typename SpatialData>
CommandResult applyMetadataImageSize(
        DataManager & dm,
        EntityId cid,
        SpatialData & data,
        std::string const & data_key,
        ImageSize const & target_size,
        std::string const & op_name,
        std::string const & params_json,
        ImageSize * out_previous_size) {
    if (!data.isStorageContiguous() || data.isLazy()) {
        return CommandResult::error(
                op_name + " cannot mutate view or lazy spatial container '" + data_key + "'");
    }

    ImageSize const prev_size = data.getImageSize();
    if (out_previous_size != nullptr) {
        *out_previous_size = prev_size;
    }

    VersionedEntityId const before_vid = detail::snapshotContainerVersion(dm, cid);
    std::size_t const elem_count = data.getTotalEntryCount();

    data.setImageSize(target_size);

    if (data.getImageSize() != prev_size) {
        data.notifyObservers();
        commitImageSizeMetadataOpNode(dm, before_vid, elem_count, op_name, params_json);
    }

    return CommandResult::ok({data_key});
}

[[nodiscard]] CommandResult applyToContainer(
        DataManager & dm,
        EntityId cid,
        std::string const & data_key,
        ImageSize const & target_size,
        std::string const & op_name,
        std::string const & params_json,
        ImageSize * out_previous_size) {
    auto var_opt = dm.getDataVariant(cid);
    if (!var_opt.has_value()) {
        return CommandResult::error("Container '" + data_key + "' not found in DataManager");
    }

    return std::visit(
            [&](auto & ptr) -> CommandResult {
                using DataT = std::decay_t<decltype(*ptr)>;
                if (!ptr) {
                    return CommandResult::error("Container pointer for '" + data_key + "' is null");
                }
                if constexpr (std::is_same_v<DataT, PointData> ||
                              std::is_same_v<DataT, LineData> ||
                              std::is_same_v<DataT, MaskData>) {
                    return applyMetadataImageSize(
                            dm,
                            cid,
                            *ptr,
                            data_key,
                            target_size,
                            op_name,
                            params_json,
                            out_previous_size);
                } else {
                    return CommandResult::error(
                            op_name + " only supports PointData, LineData, and MaskData (key '" +
                            data_key + "' has unsupported type)");
                }
            },
            *var_opt);
}

}// namespace

SetImageSize::SetImageSize(SetImageSizeParams p)
    : _params(std::move(p)) {}

std::string SetImageSize::commandName() const { return "SetImageSize"; }

std::string SetImageSize::toJson() const { return rfl::json::write(_params); }

bool SetImageSize::isUndoable() const { return true; }

CommandResult SetImageSize::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("SetImageSize requires CommandContext::data_manager");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("SetImageSize requires a non-empty data_key");
    }
    if (_params.image_size.width <= 0 || _params.image_size.height <= 0) {
        return CommandResult::error(
                "SetImageSize requires positive image_size width and height (got " +
                std::to_string(_params.image_size.width) + "x" +
                std::to_string(_params.image_size.height) + ")");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (!cid.isValid()) {
        return CommandResult::error(
                "Data key '" + _params.data_key + "' not found in DataManager");
    }

    ImageSize prev_size{};
    CommandResult const res = applyToContainer(
            *ctx.data_manager,
            cid,
            _params.data_key,
            _params.image_size,
            "SetImageSize",
            toJson(),
            &prev_size);
    if (!res.success) {
        return res;
    }

    _container_id = cid;
    _previous_image_size = prev_size;
    _executed = true;
    return res;
}

CommandResult SetImageSize::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("SetImageSize::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("SetImageSize::undo requires CommandContext::data_manager");
    }

    EntityId const target_cid = ctx.data_manager->hasData(_container_id)
                                        ? _container_id
                                        : ctx.data_manager->resolveDataKey(_params.data_key);
    if (!target_cid.isValid()) {
        return CommandResult::error(
                "Target container '" + _params.data_key + "' not found during undo");
    }

    CommandResult const res = applyToContainer(
            *ctx.data_manager,
            target_cid,
            _params.data_key,
            _previous_image_size,
            "Undo(SetImageSize)",
            toJson(),
            nullptr);
    if (!res.success) {
        return res;
    }

    _executed = false;
    return res;
}

}// namespace commands

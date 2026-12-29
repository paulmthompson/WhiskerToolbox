/**
 * @file ChangeImageSize.cpp
 * @brief Implementation of the ChangeImageSize command for PointData, LineData, and MaskData.
 */

#include "ChangeImageSize.hpp"

#include "Core/CommandContext.hpp"
#include "Identity/CommandProvenanceHelpers.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/utils/ContainerConcepts.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include <rfl/json.hpp>

namespace commands {

namespace {

void commitImageSizeChangeOpNode(
        DataManager & dm,
        VersionedEntityId before_vid,
        std::size_t elem_count,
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
            .steps = {StepRecipe{.operation_name = "ChangeImageSize", .params_json = params_json}}}));
}

template<Neuralyzer::Concepts::MutableImageSizeContainer SpatialData>
CommandResult applyImageSizeChange(
        DataManager & dm,
        EntityId cid,
        SpatialData & data,
        ChangeImageSizeParams const & params,
        std::string const & params_json) {
    if (!data.isStorageContiguous() || data.isLazy()) {
        return CommandResult::error(
                "ChangeImageSize cannot mutate view or lazy spatial container '" + params.data_key + "'");
    }

    VersionedEntityId const before_vid = detail::snapshotContainerVersion(dm, cid);
    std::size_t const elem_count = data.getTotalEntryCount();
    ImageSize const initial_size = data.getImageSize();

    if (params.original_width.has_value() && params.original_height.has_value()) {
        data.setImageSize(ImageSize{.width = *params.original_width, .height = *params.original_height});
    }

    ImageSize const target{.width = params.width, .height = params.height};
    ImageSize const current = data.getImageSize();
    if (current.width > 0 && current.height > 0 && current != target) {
        data.changeImageSize(target);
    } else {
        data.setImageSize(target);
    }

    if (data.getImageSize() != initial_size ||
        (params.original_width.has_value() && current != target)) {
        data.notifyObservers();
    }

    commitImageSizeChangeOpNode(dm, before_vid, elem_count, params_json);

    return CommandResult::ok({params.data_key});
}

}// namespace

ChangeImageSize::ChangeImageSize(ChangeImageSizeParams p)
    : _params(std::move(p)) {}

std::string ChangeImageSize::commandName() const { return "ChangeImageSize"; }

std::string ChangeImageSize::toJson() const { return rfl::json::write(_params); }

CommandResult ChangeImageSize::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("ChangeImageSize requires CommandContext::data_manager");
    }
    if (_params.width <= 0 || _params.height <= 0) {
        return CommandResult::error(
                "ChangeImageSize requires positive target width and height (got " +
                std::to_string(_params.width) + "x" + std::to_string(_params.height) + ")");
    }

    if (_params.original_width.has_value() != _params.original_height.has_value()) {
        return CommandResult::error(
                "ChangeImageSize requires both original_width and original_height when specifying source size");
    }

    if (_params.original_width.has_value() &&
        (*_params.original_width <= 0 || *_params.original_height <= 0)) {
        return CommandResult::error(
                "ChangeImageSize requires positive original_width and original_height");
    }

    EntityId const cid = ctx.data_manager->resolveDataKey(_params.data_key);
    auto const dm_type = ctx.data_manager->getType(_params.data_key);
    auto const params_json = toJson();
    switch (dm_type) {
        case DM_DataType::Points: {
            auto pts = ctx.data_manager->getData<PointData>(_params.data_key);
            if (!pts) {
                return CommandResult::error("PointData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*ctx.data_manager, cid, *pts, _params, params_json);
        }
        case DM_DataType::Line: {
            auto lines = ctx.data_manager->getData<LineData>(_params.data_key);
            if (!lines) {
                return CommandResult::error("LineData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*ctx.data_manager, cid, *lines, _params, params_json);
        }
        case DM_DataType::Mask: {
            auto masks = ctx.data_manager->getData<MaskData>(_params.data_key);
            if (!masks) {
                return CommandResult::error("MaskData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*ctx.data_manager, cid, *masks, _params, params_json);
        }
        case DM_DataType::Unknown:
            return CommandResult::error("Data key '" + _params.data_key + "' not found in DataManager");
        default:
            return CommandResult::error(
                    "ChangeImageSize only supports PointData, LineData, and MaskData (key '" +
                    _params.data_key + "' has unsupported type)");
    }
}

}// namespace commands

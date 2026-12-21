/**
 * @file ChangeImageSize.cpp
 * @brief Implementation of the ChangeImageSize command for PointData, LineData, and MaskData.
 */

#include "ChangeImageSize.hpp"

#include "Core/CommandContext.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "DataManager/DataManager.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include <rfl/json.hpp>

namespace commands {

namespace {

template<typename SpatialData>
CommandResult applyImageSizeChange(SpatialData & data, ChangeImageSizeParams const & params) {
    if (!data.isStorageContiguous() || data.isLazy()) {
        return CommandResult::error(
                "ChangeImageSize cannot mutate view or lazy spatial container '" + params.data_key + "'");
    }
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

    auto const dm_type = ctx.data_manager->getType(_params.data_key);
    switch (dm_type) {
        case DM_DataType::Points: {
            auto pts = ctx.data_manager->getData<PointData>(_params.data_key);
            if (!pts) {
                return CommandResult::error("PointData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*pts, _params);
        }
        case DM_DataType::Line: {
            auto lines = ctx.data_manager->getData<LineData>(_params.data_key);
            if (!lines) {
                return CommandResult::error("LineData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*lines, _params);
        }
        case DM_DataType::Mask: {
            auto masks = ctx.data_manager->getData<MaskData>(_params.data_key);
            if (!masks) {
                return CommandResult::error("MaskData key '" + _params.data_key + "' could not be retrieved");
            }
            return applyImageSizeChange(*masks, _params);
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

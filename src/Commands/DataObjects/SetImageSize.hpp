/**
 * @file SetImageSize.hpp
 * @brief Undoable command to set the metadata `ImageSize` of a spatial container without rescaling coordinates.
 *
 * Updates the coordinate-space dimensions (`ImageSize`) of a hosted `PointData`, `LineData`, or
 * `MaskData` container in place without modifying element coordinates or element `EntityId`s.
 * Because only container metadata changes, every execution is `O(1)` undoable by restoring the
 * previous `ImageSize` (including an unset `{-1, -1}` sentinel). When the dimensions change,
 * the container's monotonic version increments, observers are notified, and an
 * `AffineBijection1To1` + `PointwiseCoupling` provenance `OpNode` is committed.
 *
 * @note Owns metadata-only `ImageSize` updates; proportional coordinate rescaling belongs to
 *       `ChangeImageSize`.
 */

#ifndef SET_IMAGE_SIZE_COMMAND_HPP
#define SET_IMAGE_SIZE_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "Entity/EntityTypes.hpp"

#include <string>

namespace commands {

/**
 * @brief Parameters for the `SetImageSize` command.
 */
struct SetImageSizeParams {
    std::string data_key;///< Key of `PointData`, `LineData`, or `MaskData` in `DataManager`
    ImageSize image_size;///< Target positive image dimensions `{width, height}`
};

/**
 * @brief Metadata-only, always-undoable `ImageSize` update for spatial containers.
 */
class SetImageSize : public ICommand {
public:
    explicit SetImageSize(SetImageSizeParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;
    [[nodiscard]] bool isUndoable() const override;

    CommandResult execute(CommandContext const & ctx) override;
    CommandResult undo(CommandContext const & ctx) override;

private:
    SetImageSizeParams _params;
    EntityId _container_id{0};
    ImageSize _previous_image_size{};
    bool _executed{false};
};

}// namespace commands

#endif// SET_IMAGE_SIZE_COMMAND_HPP

/**
 * @file ChangeImageSize.hpp
 * @brief Command to set or rescale the ImageSize coordinate space of spatial data objects.
 */

#ifndef CHANGE_IMAGE_SIZE_COMMAND_HPP
#define CHANGE_IMAGE_SIZE_COMMAND_HPP

#include "Core/CommandResult.hpp"
#include "Core/ICommand.hpp"

#include <optional>
#include <string>

#include <rfl.hpp>
#include <rfl/json.hpp>

namespace commands {

/**
 * @brief Parameters for the ChangeImageSize command.
 *
 * When original_width and original_height are provided, setImageSize() is called first
 * to establish the source coordinate space before rescaling to (width, height).
 */
struct ChangeImageSizeParams {
    std::string data_key;              ///< Key of PointData, LineData, or MaskData in DataManager
    int width = -1;                    ///< Target image width in pixels (> 0)
    int height = -1;                   ///< Target image height in pixels (> 0)
    std::optional<int> original_width; ///< Optional source image width set prior to rescaling
    std::optional<int> original_height;///< Optional source image height set prior to rescaling
};

class ChangeImageSize : public ICommand {
public:
    explicit ChangeImageSize(ChangeImageSizeParams p);

    [[nodiscard]] std::string commandName() const override;
    [[nodiscard]] std::string toJson() const override;

    CommandResult execute(CommandContext const & ctx) override;

private:
    ChangeImageSizeParams _params;
};

}// namespace commands

#endif// CHANGE_IMAGE_SIZE_COMMAND_HPP

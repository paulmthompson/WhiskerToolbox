/**
 * @file OpenCVFormatLoader.hpp
 * @brief OpenCV `IFormatLoader` plugin for binary image `MaskData` and image-sequence `MediaData`.
 *
 * Exposes directory-based OpenCV image loading and saving through `LoaderRegistry`:
 * binary mask image stacks (`"image"`, `DM_DataType::Mask`) and ordered image-sequence
 * media directories (`"image_sequence"`, `DM_DataType::Media`).
 *
 * @note Owns only the `IFormatLoader` dispatch and config-validation boundary; directory
 *       scanning and pixel conversion live in `maskdata/` and `mediadata/` helpers.
 */

#ifndef OPENCV_FORMAT_LOADER_HPP
#define OPENCV_FORMAT_LOADER_HPP

#include "../../core/IFormatLoader.hpp"

/**
 * @brief OpenCV format loader for `MaskData` and image-sequence `MediaData`.
 */
class OpenCVFormatLoader : public IFormatLoader {
public:
    OpenCVFormatLoader() = default;
    ~OpenCVFormatLoader() override = default;

    /**
     * @brief Load data from image files using OpenCV.
     */
    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    /**
     * @brief Save data to image files using OpenCV.
     */
    LoadResult save(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config,
                    void const * data) const override;

    /**
     * @brief Check if this loader supports the format/dataType combination.
     */
    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    /**
     * @brief Return metadata for all load operations this loader supports.
     */
    std::vector<LoaderInfo> getLoaderInfo() const override;

    /**
     * @brief Return metadata for all save operations this loader supports.
     */
    std::vector<SaverInfo> getSaverInfo() const override;

    /**
     * @brief Get loader name for logging.
     */
    std::string getLoaderName() const override;

    /**
     * @brief Dry-run validate an OpenCV load config without opening any files.
     */
    [[nodiscard]] std::optional<std::string> validateLoadConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

    /**
     * @brief Dry-run validate an OpenCV mask save config without creating any files.
     */
    [[nodiscard]] std::optional<std::string> validateSaveConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

private:
    /**
     * @brief Load `MaskData` from a directory of binary mask images.
     */
    static LoadResult loadMaskDataImage(std::string const & filepath,
                                        nlohmann::json const & config);

    /**
     * @brief Load image-sequence `MediaData` from a directory of image files.
     */
    static LoadResult loadMediaDataImage(std::string const & filepath,
                                         nlohmann::json const & config);
};

#endif// OPENCV_FORMAT_LOADER_HPP

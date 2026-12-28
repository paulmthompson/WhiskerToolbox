/**
 * @file FFmpegFormatLoader.hpp
 * @brief `IFormatLoader` plugin opening FFmpeg-backed video streams as `MediaData`.
 *
 * Exposes `"video"` loading for `DM_DataType::Media` through `LoaderRegistry` by constructing
 * a `MediaData` instance backed by `VideoMediaStorage` and opening the requested video file.
 * Keeps FFmpeg decoder construction encapsulated inside `VideoMediaStorage` so no FFmpeg
 * headers leak through `DataManagerIO`.
 *
 * @note Owns only the `IFormatLoader` adapter and `LoaderInfo` metadata for video files;
 *       actual decoding, seeking, and keyframe snapping live in `VideoMediaStorage`.
 */

#ifndef FFMPEG_FORMAT_LOADER_HPP
#define FFMPEG_FORMAT_LOADER_HPP

#include "../../core/IFormatLoader.hpp"

/**
 * @brief Format loader opening video files into `VideoMediaStorage`-backed `MediaData`.
 */
class FFmpegFormatLoader : public IFormatLoader {
public:
    FFmpegFormatLoader() = default;
    ~FFmpegFormatLoader() override = default;

    /**
     * @brief Open a video file as a `VideoMediaStorage`-backed `MediaData`.
     * @param filepath Path to the video file.
     * @param dataType Must be `DM_DataType::Media`.
     * @param config Optional JSON configuration object (currently unused).
     * @return `LoadResult` holding `std::shared_ptr<MediaData>` on success or an error message.
     */
    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    /**
     * @brief Return true when @p format is `"video"` and @p dataType is `DM_DataType::Media`.
     */
    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    /**
     * @brief Return `LoaderInfo` metadata for FFmpeg video loading.
     */
    std::vector<LoaderInfo> getLoaderInfo() const override;

    /**
     * @brief Return the human-readable loader name (`"FFmpegFormatLoader"`).
     */
    std::string getLoaderName() const override;

    /**
     * @brief Dry-run validate a video load configuration without opening the file.
     */
    [[nodiscard]] std::optional<std::string> validateLoadConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;
};

#endif// FFMPEG_FORMAT_LOADER_HPP

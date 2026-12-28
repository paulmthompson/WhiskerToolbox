/**
 * @file Media_Data_Image.hpp
 * @brief Path-free load options and loader for OpenCV image-sequence `MediaData`.
 *
 * Defines `ImageSequenceMediaLoadFormat` (suitable for `reflect-cpp` JSON parsing and
 * `ParameterSchema` extraction) and the directory-scanning loader returning a `MediaData`
 * backed by `ImageSequenceMediaStorage`. Separating directory traversal and regex filtering
 * into Tier-2 `DataManagerOpenCV` keeps Tier-1 `MediaData` free of JSON and IO policies.
 *
 * @note Owns only directory discovery, extension/regex filtering, and `MediaData` assembly;
 *       does not own pixel caching, OpenCV frame decoding internals, or `LoaderRegistry` registration.
 */

#ifndef MEDIA_DATA_IMAGE_HPP
#define MEDIA_DATA_IMAGE_HPP

#include <memory>
#include <optional>
#include <string>

class MediaData;

/**
 * @brief Display color format for loading an image-sequence `MediaData`.
 */
enum class MediaLoadDisplayFormat {
    Color,
    Gray,
};

/**
 * @brief Path-free format options for loading image-sequence `MediaData` from a directory.
 */
struct ImageSequenceMediaLoadFormat {
    std::string file_extensions = ".png,.jpg,.jpeg";                      ///< Comma-separated extensions (e.g. ".png,.jpg")
    std::string filename_pattern;                                         ///< Optional regex matched via std::regex_search
    bool sort_by_name = true;                                             ///< Sort discovered paths lexicographically
    MediaLoadDisplayFormat display_format = MediaLoadDisplayFormat::Color;///< Output pixel format (Color or Gray)
    bool recursive_search = false;                                        ///< Recurse into subdirectories when true
};

/**
 * @brief Validate cross-field/regex syntax rules on @p format without touching disk.
 *
 * @param format Options struct to validate.
 * @return `std::nullopt` if valid, or a descriptive error message on invalid extensions or regex.
 */
[[nodiscard]] std::optional<std::string> validateImageSequenceMediaLoadFormat(
        ImageSequenceMediaLoadFormat const & format);

/**
 * @brief Load an image-sequence `MediaData` from a directory of image files.
 *
 * Scans @p directory_path for regular files matching `format.file_extensions` and
 * `format.filename_pattern`, sorts them when `format.sort_by_name` is true, and constructs a
 * `MediaData` backed by `ImageSequenceMediaStorage` configured with `format.display_format`.
 *
 * @param directory_path Filesystem path to the directory containing image files.
 * @param format Path-free filtering, sorting, and display-format options.
 * @param error_out Optional diagnostic output populated when `nullptr` is returned.
 * @return Non-null `std::shared_ptr<MediaData>` on success, or `nullptr` if the directory does
 *         not exist, options are invalid, or zero matching image files are found.
 */
[[nodiscard]] std::shared_ptr<MediaData> loadImageSequenceMedia(
        std::string const & directory_path,
        ImageSequenceMediaLoadFormat const & format = {},
        std::string * error_out = nullptr);

#endif// MEDIA_DATA_IMAGE_HPP

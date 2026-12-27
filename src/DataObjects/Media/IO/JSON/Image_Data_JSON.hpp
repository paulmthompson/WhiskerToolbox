/**
 * @file Image_Data_JSON.hpp
 * @brief JSON configuration adapter for loading image-sequence `MediaData` objects.
 *
 * Translates JSON loader keys (`file_extensions`, `filename_pattern`, `sort_by_name`,
 * `display_format`, `recursive_search`) into `ImageLoaderOptions` and delegates directory
 * scanning and storage construction to `load(ImageLoaderOptions const &)`. Forward-declaring
 * `MediaData` and `nlohmann::json` keeps header coupling minimal for registration units.
 *
 * @note Owns only JSON-to-`ImageLoaderOptions` parsing; does not own directory traversal,
 *       frame decoding, or media factory registration.
 */

#ifndef IMAGE_DATA_JSON_HPP
#define IMAGE_DATA_JSON_HPP

#include <nlohmann/json_fwd.hpp>

#include <memory>
#include <string>

class MediaData;

/**
 * @brief Load an image-sequence `MediaData` from a directory using JSON configuration keys.
 *
 * @param file_path Directory path containing the image files to scan.
 * @param item JSON object carrying optional keys (`file_extensions`, `filename_pattern`,
 *             `sort_by_name`, `display_format`, `recursive_search`).
 * @return Non-null `std::shared_ptr<MediaData>` backed by `ImageSequenceMediaStorage`
 *         (empty if the directory is missing, the regex is invalid, or no files match).
 */
std::shared_ptr<MediaData> load_into_ImageData(std::string const & file_path, nlohmann::basic_json<> const & item);

#endif// IMAGE_DATA_JSON_HPP
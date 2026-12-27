/**
 * @file Image_Data_Loader.hpp
 * @brief Directory-scanning loader for image-sequence `MediaData` objects.
 *
 * Scans a filesystem directory (optionally recursively) for image files matching a set of
 * extensions and an optional filename regex, sorts the discovered paths if requested, and
 * wraps them in a `MediaData` instance backed by `ImageSequenceMediaStorage`. Keeping
 * directory filtering and sorting options in a dedicated loader keeps `ImageSequenceMediaStorage`
 * focused on ordered path indexing and on-demand OpenCV frame decoding.
 *
 * @note Owns only filesystem discovery, filtering options, and `MediaData` assembly; does
 *       not decode pixel buffers eagerly, parse JSON configs, or register media factories.
 */

#ifndef IMAGE_DATA_LOADER_HPP
#define IMAGE_DATA_LOADER_HPP

#include "Media/Media_Data.hpp"

#include <memory>
#include <set>
#include <string>

/**
 * @struct ImageLoaderOptions
 *
 * @brief Options for loading an image-sequence `MediaData` from a directory of image files.
 *
 * @var ImageLoaderOptions::directory_path
 * The directory containing the image files to load.
 *
 * @var ImageLoaderOptions::file_extensions
 * Set of file extensions to include (e.g., {".png", ".jpg", ".jpeg"}).
 *
 * @var ImageLoaderOptions::filename_pattern
 * Optional regex pattern to search within filenames (e.g., "Ch1" to match files containing "Ch1").
 * Uses `std::regex_search`, so the pattern can match anywhere in the filename.
 * If empty, all files with matching extensions are included.
 *
 * @var ImageLoaderOptions::sort_by_name
 * If true, files are sorted lexicographically by path.
 * If false, files are kept in filesystem iteration order.
 *
 * @var ImageLoaderOptions::display_format
 * The display format for loaded images (`Gray` or `Color`).
 *
 * @var ImageLoaderOptions::recursive_search
 * If true, search recursively in subdirectories.
 * If false, only search in the specified directory.
 */
struct ImageLoaderOptions {
    std::string directory_path = ".";
    std::set<std::string> file_extensions = {".png", ".jpg", ".jpeg"};
    std::string filename_pattern = "";
    bool sort_by_name = true;
    MediaData::DisplayFormat display_format = MediaData::DisplayFormat::Color;
    bool recursive_search = false;
};

/**
 * @brief Load an image-sequence `MediaData` from a directory of image files.
 *
 * Scans `opts.directory_path` for regular files matching `opts.file_extensions` and
 * `opts.filename_pattern`, then constructs a `MediaData` backed by
 * `ImageSequenceMediaStorage` configured with `opts.display_format`.
 *
 * Supported image formats: PNG, JPG, JPEG (any format supported by OpenCV).
 *
 * @param opts Options controlling directory traversal, filtering, sorting, and format.
 * @return Non-null `std::shared_ptr<MediaData>` backed by `ImageSequenceMediaStorage`.
 *         Returns an empty zero-frame image-sequence `MediaData` if the directory does not
 *         exist, the regex is invalid, or no files match.
 */
std::shared_ptr<MediaData> load(ImageLoaderOptions const & opts);

#endif// IMAGE_DATA_LOADER_HPP
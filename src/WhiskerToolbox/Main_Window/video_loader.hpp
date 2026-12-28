/**
 * @file video_loader.hpp
 * @brief MainWindow convenience helpers for loading `MediaData` via `LoaderRegistry`.
 *
 * Wraps format detection and `LoaderRegistry` lookup behind simple helpers for MainWindow
 * file-open dialogs and workspace restoration.
 *
 * @note Owns only extension heuristics and `MediaLoadResult` error wrapping; actual media
 *       decoding and format plugins live in `MediaData` and `DataManagerIO`.
 */
#ifndef VIDEO_LOADER_CONDITIONAL_HPP
#define VIDEO_LOADER_CONDITIONAL_HPP

#include "Media/Media_Data.hpp"
#include <memory>
#include <optional>
#include <string>

// Forward declarations
class DataManager;

/**
 * @brief Result structure for media loading operations
 */
struct MediaLoadResult {
    std::shared_ptr<MediaData> media_data;
    bool success = false;
    std::string error_message;
};

/**
 * @brief Load media data through `LoaderRegistry`.
 * @param media_type The media backend category to load (`Video`, `Images`, or `HDF5`).
 * @param file_path Path to the media file or image directory.
 * @return MediaLoadResult containing the loaded data or error information.
 */
MediaLoadResult loadMediaData(MediaData::MediaType media_type, std::string const & file_path);

/**
 * @brief Detect media type from file extension
 * @param file_path Path to the media file
 * @return Optional MediaType if extension is recognized, nullopt otherwise
 */
std::optional<MediaData::MediaType> detectMediaTypeFromExtension(std::string const & file_path);

/**
 * @brief Load video data based on file extension and available features (legacy function)
 * @param file_path Path to the video file
 * @param data_manager Pointer to the DataManager instance
 * @return true if successful, false otherwise
 * @deprecated Use loadMediaData with explicit MediaType instead
 */
bool loadVideoData(std::string const & file_path, DataManager * data_manager);

#endif// VIDEO_LOADER_CONDITIONAL_HPP

/**
 * @file Image_Data_Loader.cpp
 * @brief Implementation of the directory-scanning image-sequence `MediaData` loader.
 */

#include "Image_Data_Loader.hpp"

#include "Media/storage/ImageSequenceMediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <regex>
#include <utility>
#include <vector>

std::shared_ptr<MediaData> load(ImageLoaderOptions const & opts) {
    auto make_empty_image_media = []() {
        return std::make_shared<MediaData>(MediaStorageWrapper{ImageSequenceMediaStorage{}});
    };

    // Validate directory
    if (!std::filesystem::exists(opts.directory_path) || !std::filesystem::is_directory(opts.directory_path)) {
        std::cerr << "Error: Directory does not exist: " << opts.directory_path << '\n';
        return make_empty_image_media();
    }

    // Get list of image files matching the criteria
    std::vector<std::filesystem::path> image_files;
    std::regex filename_regex;

    // Compile regex pattern if provided
    if (!opts.filename_pattern.empty()) {
        try {
            filename_regex = std::regex(opts.filename_pattern);
        } catch (std::regex_error const & e) {
            std::cerr << "Error: Invalid regex pattern '" << opts.filename_pattern << "': " << e.what() << '\n';
            return make_empty_image_media();
        }
    }

    // Function to check if a file should be included
    auto should_include_file = [&](std::filesystem::path const & file_path) -> bool {
        // Check file extension
        std::string const extension = file_path.extension().string();
        if (!opts.file_extensions.contains(extension)) {
            return false;
        }

        // Check filename pattern if provided
        if (!opts.filename_pattern.empty()) {
            std::string const filename = file_path.filename().string();
            if (!std::regex_search(filename, filename_regex)) {
                return false;
            }
        }

        return true;
    };

    // Collect files
    if (opts.recursive_search) {
        for (auto const & entry: std::filesystem::recursive_directory_iterator(opts.directory_path)) {
            if (entry.is_regular_file() && should_include_file(entry.path())) {
                image_files.push_back(entry.path());
            }
        }
    } else {
        for (auto const & entry: std::filesystem::directory_iterator(opts.directory_path)) {
            if (entry.is_regular_file() && should_include_file(entry.path())) {
                image_files.push_back(entry.path());
            }
        }
    }

    if (image_files.empty()) {
        std::cout << "Warning: No image files found in directory with matching criteria: " << opts.directory_path << '\n';
        std::cout << "  Extensions: ";
        for (auto const & ext: opts.file_extensions) {
            std::cout << ext << " ";
        }
        if (!opts.filename_pattern.empty()) {
            std::cout << "  Pattern: " << opts.filename_pattern;
        }
        std::cout << '\n';
        return make_empty_image_media();
    }

    // Sort files if requested
    if (opts.sort_by_name) {
        std::ranges::sort(image_files);
    }

    auto const file_count = image_files.size();
    auto media_data = std::make_shared<MediaData>(
            MediaStorageWrapper{ImageSequenceMediaStorage{std::move(image_files)}});
    media_data->setFormat(opts.display_format);

    std::cout << "Loaded " << file_count << " image files from " << opts.directory_path << '\n';

    return media_data;
}
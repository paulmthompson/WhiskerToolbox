/**
 * @file Media_Data_Image.cpp
 * @brief Implementation of the OpenCV directory-scanning image-sequence `MediaData` loader.
 */

#include "Media_Data_Image.hpp"

#include "Media/Media_Data.hpp"
#include "Media/storage/ImageSequenceMediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] std::string trimWhitespace(std::string_view input) {
    std::size_t start = 0;
    while (start < input.size() &&
           std::isspace(static_cast<unsigned char>(input[start])) != 0) {
        ++start;
    }
    std::size_t end = input.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

[[nodiscard]] std::set<std::string> parseExtensionList(std::string const & csv) {
    std::set<std::string> extensions;
    std::stringstream ss(csv);
    std::string token;
    while (std::getline(ss, token, ',')) {
        std::string cleaned = trimWhitespace(token);
        if (cleaned.empty()) {
            continue;
        }
        if (cleaned.front() != '.') {
            cleaned.insert(cleaned.begin(), '.');
        }
        extensions.insert(std::move(cleaned));
    }
    return extensions;
}

[[nodiscard]] MediaData::DisplayFormat toDisplayFormat(MediaLoadDisplayFormat fmt) noexcept {
    switch (fmt) {
        case MediaLoadDisplayFormat::Gray:
            return MediaData::DisplayFormat::Gray;
        case MediaLoadDisplayFormat::Color:
            return MediaData::DisplayFormat::Color;
    }
    return MediaData::DisplayFormat::Color;
}

}// namespace

std::optional<std::string> validateImageSequenceMediaLoadFormat(
        ImageSequenceMediaLoadFormat const & format) {
    if (parseExtensionList(format.file_extensions).empty()) {
        return "Image sequence loader requires at least one file extension in 'file_extensions'";
    }

    if (!format.filename_pattern.empty()) {
        try {
            std::regex const compiled(format.filename_pattern);
            static_cast<void>(compiled);
        } catch (std::regex_error const & e) {
            return "Invalid regex pattern '" + format.filename_pattern + "': " + e.what();
        }
    }

    return std::nullopt;
}

std::shared_ptr<MediaData> loadImageSequenceMedia(
        std::string const & directory_path,
        ImageSequenceMediaLoadFormat const & format,
        std::string * error_out) {
    auto fail = [&](std::string const & msg) -> std::shared_ptr<MediaData> {
        if (error_out != nullptr) {
            *error_out = msg;
        }
        return nullptr;
    };

    if (auto err = validateImageSequenceMediaLoadFormat(format)) {
        return fail(*err);
    }

    std::error_code ec;
    std::filesystem::path const dir(directory_path);
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return fail("Image directory does not exist: " + directory_path);
    }

    auto const extensions = parseExtensionList(format.file_extensions);
    std::regex filename_regex;
    if (!format.filename_pattern.empty()) {
        try {
            filename_regex = std::regex(format.filename_pattern);
        } catch (std::regex_error const & e) {
            return fail("Invalid regex pattern '" + format.filename_pattern + "': " + e.what());
        }
    }

    auto should_include = [&](std::filesystem::path const & file_path) -> bool {
        std::string const ext = file_path.extension().string();
        if (!extensions.contains(ext)) {
            return false;
        }
        if (!format.filename_pattern.empty()) {
            std::string const name = file_path.filename().string();
            if (!std::regex_search(name, filename_regex)) {
                return false;
            }
        }
        return true;
    };

    std::vector<std::filesystem::path> image_files;
    if (format.recursive_search) {
        for (auto const & entry: std::filesystem::recursive_directory_iterator(dir, ec)) {
            if (ec) {
                break;
            }
            if (entry.is_regular_file(ec) && !ec && should_include(entry.path())) {
                image_files.push_back(entry.path());
            }
        }
    } else {
        for (auto const & entry: std::filesystem::directory_iterator(dir, ec)) {
            if (ec) {
                break;
            }
            if (entry.is_regular_file(ec) && !ec && should_include(entry.path())) {
                image_files.push_back(entry.path());
            }
        }
    }

    if (image_files.empty()) {
        return fail("No matching image files found in directory: " + directory_path);
    }

    if (format.sort_by_name) {
        std::ranges::sort(image_files);
    }

    auto media = std::make_shared<MediaData>(
            MediaStorageWrapper{ImageSequenceMediaStorage{std::move(image_files)}});
    media->setFormat(toDisplayFormat(format.display_format));
    return media;
}

/**
 * @file ImageSequenceMediaStorage.cpp
 * @brief Implementation of the OpenCV-backed image-sequence media storage backend.
 */

#include "Media/storage/ImageSequenceMediaStorage.hpp"

#include "CoreUtilities/string_manip.hpp"

#include <opencv2/core/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <set>
#include <system_error>
#include <utility>

namespace {

cv::Mat convertToDisplayFormat(
        cv::Mat const & image,
        MediaDisplayFormat format,
        MediaStorage::BitDepth & detected_depth) {
    cv::Mat converted_image;

    if (image.depth() == CV_16U || image.depth() == CV_32F) {
        detected_depth = MediaStorage::BitDepth::Bit32;
    } else {
        detected_depth = MediaStorage::BitDepth::Bit8;
    }

    if (format == MediaDisplayFormat::Gray) {
        if (image.channels() > 1) {
            cv::cvtColor(image, converted_image, cv::COLOR_BGR2GRAY);
        } else {
            converted_image = image.clone();
        }

        if (detected_depth == MediaStorage::BitDepth::Bit32) {
            if (converted_image.depth() == CV_16U) {
                cv::Mat temp_float;
                converted_image.convertTo(temp_float, CV_32F, 255.0 / 65535.0);
                converted_image = temp_float;
            } else if (converted_image.depth() != CV_32F) {
                cv::Mat temp_float;
                converted_image.convertTo(temp_float, CV_32F);
                converted_image = temp_float;
            }
            double min_val = 0.0;
            double max_val = 0.0;
            cv::minMaxLoc(converted_image, &min_val, &max_val);
            if (max_val > 255.0 || min_val < 0.0) {
                cv::Mat temp_normalized;
                cv::normalize(converted_image, temp_normalized, 0.0, 255.0, cv::NORM_MINMAX, CV_32F);
                converted_image = temp_normalized;
            }
        } else {
            if (converted_image.depth() != CV_8U) {
                converted_image.convertTo(converted_image, CV_8U);
            }
        }
    } else {
        if (image.channels() == 1) {
            cv::cvtColor(image, converted_image, cv::COLOR_GRAY2BGRA);
        } else {
            cv::cvtColor(image, converted_image, cv::COLOR_BGR2BGRA);
        }

        if (converted_image.depth() != CV_8U) {
            converted_image.convertTo(converted_image, CV_8U);
        }
        detected_depth = MediaStorage::BitDepth::Bit8;
    }

    return converted_image;
}

}// namespace

ImageSequenceMediaStorage::ImageSequenceMediaStorage(
        std::vector<std::filesystem::path> image_paths)
    : _image_paths(std::move(image_paths)) {}

void ImageSequenceMediaStorage::setImagePaths(std::vector<std::filesystem::path> image_paths) {
    _image_paths = std::move(image_paths);
}

std::optional<MediaLoadMetadata> ImageSequenceMediaStorage::loadMediaImpl(
        std::string const & path,
        MediaDisplayFormat /*format*/) {
    _image_paths.clear();

    std::error_code ec;
    std::filesystem::path const dir_path(path);
    if (!std::filesystem::exists(dir_path, ec) || !std::filesystem::is_directory(dir_path, ec)) {
        return std::nullopt;
    }

    auto const file_extensions = std::set<std::string>{".png", ".jpg"};

    for (auto const & entry: std::filesystem::directory_iterator(dir_path, ec)) {
        if (ec) {
            break;
        }
        if (file_extensions.contains(entry.path().extension().string())) {
            _image_paths.push_back(entry.path());
        }
    }

    if (_image_paths.empty()) {
        std::cout << "Warning: No images found in directory with matching extensions ";
        for (auto const & ext: file_extensions) {
            std::cout << ext << " ";
        }
        std::cout << '\n';
    }

    return MediaLoadMetadata{
            .total_frame_count = static_cast<int>(_image_paths.size()),
            .image_size = ImageSize{.width = 640, .height = 480},
            .bit_depth = MediaStorage::BitDepth::Bit8,
            .has_dimensions = false};
}

std::optional<DecodedMediaFrame> ImageSequenceMediaStorage::loadFrameImpl(
        int frame_id,
        MediaDisplayFormat format) const {
    if (frame_id < 0 || static_cast<std::size_t>(frame_id) >= _image_paths.size()) {
        std::cout << "Error: Requested frame ID is out of bounds for Media Data\n";
        return std::nullopt;
    }

    cv::Mat const loaded_image = cv::imread(
            _image_paths[static_cast<std::size_t>(frame_id)].string(),
            cv::IMREAD_UNCHANGED);
    if (loaded_image.empty()) {
        return std::nullopt;
    }

    MediaStorage::BitDepth detected_depth = MediaStorage::BitDepth::Bit8;
    cv::Mat converted_image = convertToDisplayFormat(loaded_image, format, detected_depth);
    if (!converted_image.isContinuous()) {
        converted_image = converted_image.clone();
    }

    ImageSize const frame_size{.width = loaded_image.cols, .height = loaded_image.rows};

    if (detected_depth == MediaStorage::BitDepth::Bit32) {
        auto const * float_ptr = reinterpret_cast<float const *>(converted_image.data);
        return DecodedMediaFrame{
                .pixels = MediaStorage::ImageData32(float_ptr, float_ptr + converted_image.total()),
                .image_size = frame_size,
                .bit_depth = MediaStorage::BitDepth::Bit32};
    }

    std::size_t const num_bytes = converted_image.total() * converted_image.elemSize();
    auto const * uint8_ptr = static_cast<std::uint8_t const *>(converted_image.data);
    return DecodedMediaFrame{
            .pixels = MediaStorage::ImageData8(uint8_ptr, uint8_ptr + num_bytes),
            .image_size = frame_size,
            .bit_depth = MediaStorage::BitDepth::Bit8};
}

std::string ImageSequenceMediaStorage::getFrameIDImpl(int frame_id) const {
    if (frame_id < 0 || static_cast<std::size_t>(frame_id) >= _image_paths.size()) {
        return {};
    }
    return _image_paths[static_cast<std::size_t>(frame_id)].filename().string();
}

int ImageSequenceMediaStorage::getFrameIndexFromNumberImpl(int frame_id) const {
    for (std::size_t i = 0; i < _image_paths.size(); ++i) {
        std::string const digits = extract_numbers_from_string(
                _image_paths[i].filename().string());
        int parsed = 0;
        auto const [ptr, ec] = std::from_chars(
                digits.data(),
                digits.data() + digits.size(),
                parsed);
        if (ec == std::errc{} && ptr == digits.data() + digits.size() && parsed == frame_id) {
            return static_cast<int>(i);
        }
    }
    std::cout << "No matching frame found for requested ID\n";
    return 0;
}

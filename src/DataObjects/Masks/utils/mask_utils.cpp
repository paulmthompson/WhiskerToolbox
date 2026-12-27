#include "mask_utils.hpp"

#include "Masks/Mask_Data.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iostream>


std::shared_ptr<MaskData> apply_binary_image_algorithm(
        MaskData const * mask_data,
        std::function<Image(Image const &)> const & binary_processor,
        std::function<void(int)> const & progress_callback,
        bool preserve_empty_masks) {

    if (!mask_data) {
        progress_callback(100);
        return std::make_shared<MaskData>();
    }

    // Get image dimensions
    auto image_size = mask_data->getImageSize();
    if (image_size.width <= 0 || image_size.height <= 0) {
        // Use default size if mask data doesn't specify
        image_size.width = 256;
        image_size.height = 256;
    }

    // Count total masks to process for progress calculation
    size_t const total_masks = mask_data->getTotalEntryCount();

    if (total_masks == 0) {
        auto result_mask_data = std::make_shared<MaskData>();
        result_mask_data->setImageSize(image_size);
        progress_callback(100);
        return result_mask_data;
    }

    progress_callback(0);

    auto builder = MaskData::builder();
    builder.reserve(total_masks);
    size_t processed_masks = 0;

    for (auto const elem: mask_data->elements()) {
        TimeFrameIndex const time = elem.time();
        Mask2D const & mask = elem.data();

        if (mask.empty()) {
            if (preserve_empty_masks) {
                builder.append(time, Mask2D{});
            }
            processed_masks++;
            continue;
        }

        // Convert mask to binary image
        Image const binary_image = mask_to_binary_image(mask, image_size);

        // Apply the binary processing algorithm
        Image const processed_image = binary_processor(binary_image);

        // Convert processed image back to mask points
        Mask2D processed_mask = binary_image_to_mask(processed_image);

        // Add the processed mask to result (only if it has points)
        if (!processed_mask.empty()) {
            builder.append(time, std::move(processed_mask));
        }

        processed_masks++;

        // Update progress
        int const progress = static_cast<int>(
                std::round(static_cast<double>(processed_masks) / static_cast<double>(total_masks) * 100.0));
        progress_callback(progress);
    }

    auto result_mask_data = std::move(builder).build();
    result_mask_data->setImageSize(image_size);
    progress_callback(100);
    return result_mask_data;
}

Image mask_to_binary_image(Mask2D const & mask, ImageSize image_size) {
    if (image_size.width <= 0 || image_size.height <= 0) {
        return {{}, image_size};
    }

    auto const w = static_cast<std::size_t>(image_size.width);
    auto const h = static_cast<std::size_t>(image_size.height);
    std::vector<uint8_t> image_data(w * h, 0);

    // Set mask points to 1 in the binary image
    for (auto const & point: mask) {
        if (point.x < static_cast<uint32_t>(image_size.width) &&
            point.y < static_cast<uint32_t>(image_size.height)) {
            image_data[static_cast<std::size_t>(point.y) * w + static_cast<std::size_t>(point.x)] = 1;
        }
    }

    return {std::move(image_data), image_size};
}

Mask2D binary_image_to_mask(Image const & binary_image) {
    std::vector<Point2D<uint32_t>> mask_points;

    for (int y = 0; y < binary_image.size.height; ++y) {
        for (int x = 0; x < binary_image.size.width; ++x) {
            if (binary_image.at(y, x) > 0) {
                mask_points.emplace_back(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
            }
        }
    }

    return Mask2D(mask_points);
}

int map_dest_to_source(int dest_coord, int source_size, int dest_size) {
    assert(source_size > 0 && "map_dest_to_source: source_size must be > 0");
    assert(dest_size > 0 && "map_dest_to_source: dest_size must be > 0");

    if (source_size == 1) {
        return 0;
    }

    double const scale = static_cast<double>(source_size) / static_cast<double>(dest_size);
    int const source = static_cast<int>(std::lround(
            (static_cast<double>(dest_coord) + 0.5) * scale - 0.5));
    return std::clamp(source, 0, source_size - 1);
}

Mask2D resize_mask(Mask2D const & mask, ImageSize const & source_size, ImageSize const & dest_size) {
    // Validate input parameters
    if (mask.empty() || source_size.width <= 0 || source_size.height <= 0 ||
        dest_size.width <= 0 || dest_size.height <= 0) {
        return {};
    }

    // If sizes are the same, return a copy of the original mask
    if (source_size.width == dest_size.width && source_size.height == dest_size.height) {
        return mask;
    }

    auto const src_w = static_cast<std::size_t>(source_size.width);
    auto const src_h = static_cast<std::size_t>(source_size.height);
    auto const dst_w = static_cast<std::size_t>(dest_size.width);
    auto const dst_h = static_cast<std::size_t>(dest_size.height);

    // Create a binary image from the mask
    std::vector<uint8_t> source_image(src_w * src_h, 0);

    // Set mask pixels to 1
    for (auto const & point: mask) {
        if (point.x < static_cast<uint32_t>(source_size.width) &&
            point.y < static_cast<uint32_t>(source_size.height)) {
            source_image[static_cast<std::size_t>(point.y) * src_w + static_cast<std::size_t>(point.x)] = 1;
        }
    }

    // Create the destination image
    std::vector<uint8_t> dest_image(dst_w * dst_h, 0);

    // Perform nearest neighbor interpolation
    for (int dest_y = 0; dest_y < dest_size.height; ++dest_y) {
        int const source_y =
                map_dest_to_source(dest_y, source_size.height, dest_size.height);
        auto const dst_row = static_cast<std::size_t>(dest_y) * dst_w;
        auto const src_row = static_cast<std::size_t>(source_y) * src_w;

        for (int dest_x = 0; dest_x < dest_size.width; ++dest_x) {
            int const source_x =
                    map_dest_to_source(dest_x, source_size.width, dest_size.width);

            dest_image[dst_row + static_cast<std::size_t>(dest_x)] =
                    source_image[src_row + static_cast<std::size_t>(source_x)];
        }
    }

    // Extract the new mask points from the resized binary image
    Mask2D resized_mask;
    for (int y = 0; y < dest_size.height; ++y) {
        auto const row_offset = static_cast<std::size_t>(y) * dst_w;
        for (int x = 0; x < dest_size.width; ++x) {
            if (dest_image[row_offset + static_cast<std::size_t>(x)] > 0) {
                resized_mask.push_back({static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
            }
        }
    }

    return resized_mask;
}

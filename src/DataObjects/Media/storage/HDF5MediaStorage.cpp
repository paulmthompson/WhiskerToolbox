/**
 * @file HDF5MediaStorage.cpp
 * @brief Implementation of the HDF5 3D-volume media storage backend.
 */

#include "Media/storage/HDF5MediaStorage.hpp"

#include <H5Cpp.h>

#include <algorithm>
#include <cstddef>
#include <iostream>

std::optional<MediaLoadMetadata> HDF5MediaStorage::loadMediaImpl(
        std::string const & path,
        MediaDisplayFormat /*format*/) {
    if (path.empty()) {
        return std::nullopt;
    }

    try {
        int constexpr frame_dim = 0;
        int constexpr height_dim = 1;
        int constexpr width_dim = 2;

        H5::H5File file(path.c_str(), H5F_ACC_RDONLY);

        std::string const & key = _dataset_key.empty() ? std::string("Data") : _dataset_key;
        H5::DataSet const dataset{file.openDataSet(key)};
        H5::DataSpace const dataspace = dataset.getSpace();

        int const n_dims = dataspace.getSimpleExtentNdims();
        if (n_dims < 3) {
            std::cerr << "HDF5MediaStorage::loadMediaImpl: expected at least 3 dimensions, got "
                      << n_dims << '\n';
            return std::nullopt;
        }

        std::vector<hsize_t> dims(static_cast<std::size_t>(n_dims));
        dataspace.getSimpleExtentDims(dims.data());

        auto buffer = std::make_shared<std::vector<std::uint16_t>>(
                dims[frame_dim] * dims[height_dim] * dims[width_dim]);
        dataset.read(static_cast<void *>(buffer->data()), H5::PredType::NATIVE_UINT16);
        file.close();

        _max_val = buffer->empty()
                           ? static_cast<std::uint16_t>(0)
                           : *std::max_element(buffer->begin(), buffer->end());
        _image_size = ImageSize{
                .width = static_cast<int>(dims[width_dim]),
                .height = static_cast<int>(dims[height_dim])};
        _total_frame_count = static_cast<int>(dims[frame_dim]);
        _data = std::move(buffer);

        return MediaLoadMetadata{
                .total_frame_count = _total_frame_count,
                .image_size = _image_size,
                .bit_depth = MediaStorage::BitDepth::Bit8,
                .has_dimensions = true};
    } catch (H5::Exception const & e) {
        std::cerr << "HDF5MediaStorage::loadMediaImpl: failed to load '" << path
                  << "': " << e.getDetailMsg() << '\n';
        return std::nullopt;
    }
}

std::optional<DecodedMediaFrame> HDF5MediaStorage::loadFrameImpl(
        int frame_id,
        MediaDisplayFormat /*format*/) const {
    if (!_data || frame_id < 0 || frame_id >= _total_frame_count ||
        _image_size.height <= 0 || _image_size.width <= 0 || _max_val == 0) {
        return std::nullopt;
    }

    auto const frame_pixels = static_cast<std::size_t>(_image_size.height) *
                              static_cast<std::size_t>(_image_size.width);
    auto const start_position = static_cast<std::size_t>(frame_id) * frame_pixels;
    if (start_position + frame_pixels > _data->size()) {
        return std::nullopt;
    }

    MediaStorage::ImageData8 frame_data(frame_pixels);
    float const inv_max = 255.0f / static_cast<float>(_max_val);
    for (std::size_t i = 0; i < frame_pixels; ++i) {
        float const scaled = static_cast<float>((*_data)[start_position + i]) * inv_max;
        frame_data[i] = static_cast<std::uint8_t>(std::clamp(scaled, 0.0f, 255.0f));
    }

    return DecodedMediaFrame{
            .pixels = std::move(frame_data),
            .image_size = _image_size,
            .bit_depth = MediaStorage::BitDepth::Bit8};
}

std::string HDF5MediaStorage::getFrameIDImpl(int frame_id) {
    return std::to_string(frame_id);
}

int HDF5MediaStorage::getFrameIndexFromNumberImpl(int frame_id) {
    return frame_id;
}

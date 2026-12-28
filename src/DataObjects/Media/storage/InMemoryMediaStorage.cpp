/**
 * @file InMemoryMediaStorage.cpp
 * @brief Implementation of the multi-frame in-memory media storage backend.
 */

#include "Media/storage/InMemoryMediaStorage.hpp"

#include <cstddef>
#include <utility>

InMemoryMediaStorage::InMemoryMediaStorage(MediaStorage::BitDepth bit_depth) noexcept
    : _bit_depth(bit_depth) {}

void InMemoryMediaStorage::addImage8(MediaStorage::ImageData8 image_data, ImageSize image_size) {
    if (_bit_depth != MediaStorage::BitDepth::Bit8 || !_frames_32bit.empty()) {
        _frames_32bit.clear();
        _frames_8bit.clear();
        _bit_depth = MediaStorage::BitDepth::Bit8;
    }
    if (_frames_8bit.empty()) {
        _image_size = image_size;
    }
    _frames_8bit.push_back(std::move(image_data));
}

void InMemoryMediaStorage::addImage32(MediaStorage::ImageData32 image_data, ImageSize image_size) {
    if (_bit_depth != MediaStorage::BitDepth::Bit32 || !_frames_8bit.empty()) {
        _frames_8bit.clear();
        _frames_32bit.clear();
        _bit_depth = MediaStorage::BitDepth::Bit32;
    }
    if (_frames_32bit.empty()) {
        _image_size = image_size;
    }
    _frames_32bit.push_back(std::move(image_data));
}

void InMemoryMediaStorage::clear() noexcept {
    _frames_8bit.clear();
    _frames_32bit.clear();
    _image_size = ImageSize{.width = 0, .height = 0};
}

int InMemoryMediaStorage::getTotalFrameCountImpl() const noexcept {
    if (_bit_depth == MediaStorage::BitDepth::Bit8) {
        return static_cast<int>(_frames_8bit.size());
    }
    return static_cast<int>(_frames_32bit.size());
}

std::optional<DecodedMediaFrame> InMemoryMediaStorage::loadFrameImpl(
        int frame_id,
        MediaDisplayFormat /*format*/) {
    int const total = getTotalFrameCountImpl();
    if (frame_id < 0 || frame_id >= total) {
        return std::nullopt;
    }

    auto const idx = static_cast<std::size_t>(frame_id);
    if (_bit_depth == MediaStorage::BitDepth::Bit8) {
        return DecodedMediaFrame{
                .pixels = _frames_8bit[idx],
                .image_size = _image_size,
                .bit_depth = MediaStorage::BitDepth::Bit8};
    }

    return DecodedMediaFrame{
            .pixels = _frames_32bit[idx],
            .image_size = _image_size,
            .bit_depth = MediaStorage::BitDepth::Bit32};
}

std::string InMemoryMediaStorage::getFrameIDImpl(int frame_id) const {
    if (frame_id < 0 || frame_id >= getTotalFrameCountImpl()) {
        return {};
    }
    return std::to_string(frame_id);
}

int InMemoryMediaStorage::getFrameIndexFromNumberImpl(int frame_id) const {
    if (frame_id < 0 || frame_id >= getTotalFrameCountImpl()) {
        return 0;
    }
    return frame_id;
}

/**
 * @file VideoMediaStorage.cpp
 * @brief Implementation of the FFmpeg-backed video media storage backend.
 */

#include "Media/storage/VideoMediaStorage.hpp"

#include "Media/storage/MediaStorageWrapper.hpp"
#include "ffmpeg_wrapper/videodecoder.h"

#include <utility>

namespace {

void applyDecoderFormat(ffmpeg_wrapper::VideoDecoder & decoder, MediaDisplayFormat format) {
    switch (format) {
        case MediaDisplayFormat::Gray:
            decoder.setFormat(ffmpeg_wrapper::VideoDecoder::Gray8);
            break;
        case MediaDisplayFormat::Color:
            decoder.setFormat(ffmpeg_wrapper::VideoDecoder::ARGB);
            break;
    }
}

}// namespace

VideoMediaStorage::VideoMediaStorage()
    : _vd(std::make_unique<ffmpeg_wrapper::VideoDecoder>()) {}

VideoMediaStorage::~VideoMediaStorage() = default;

VideoMediaStorage::VideoMediaStorage(VideoMediaStorage &&) noexcept = default;
VideoMediaStorage & VideoMediaStorage::operator=(VideoMediaStorage &&) noexcept = default;

std::optional<MediaLoadMetadata> VideoMediaStorage::loadMediaImpl(
        std::string const & path,
        MediaDisplayFormat format) {
    if (!_vd || path.empty()) {
        return std::nullopt;
    }

    _loaded_path = path;
    _format = format;

    _vd->createMedia(path);
    applyDecoderFormat(*_vd, format);

    _total_frame_count = _vd->getFrameCount();
    _last_decoded_frame = -1;
    _decoder_primed = false;

    return MediaLoadMetadata{
            .total_frame_count = _total_frame_count,
            .image_size = ImageSize{.width = _vd->getWidth(), .height = _vd->getHeight()},
            .bit_depth = MediaStorage::BitDepth::Bit8,
            .has_dimensions = true};
}

void VideoMediaStorage::onDisplayFormatChangedImpl(MediaDisplayFormat format) {
    _format = format;
    if (_vd) {
        applyDecoderFormat(*_vd, format);
    }
}

std::optional<DecodedMediaFrame> VideoMediaStorage::loadFrameImpl(
        int frame_id,
        MediaDisplayFormat /*format*/) {
    if (!_vd || _total_frame_count <= 0 || frame_id < 0 || frame_id >= _total_frame_count) {
        return std::nullopt;
    }

    if (!_decoder_primed) {
        _decoder_primed = true;
        // VideoDecoder::createMedia() positions _pkt on packet 0 (I-frame 0)
        // without decoding it, while VideoDecoder::getFrame() assumes _pkt was
        // already decoded whenever seek_flag is false (nearest_iframe <= 10),
        // skipping packet 0 via ++_pkt and spinning forever waiting for a P/B
        // frame PTS that cannot decode without I-frame 0. Priming frame 0
        // decodes I-frame 0 cleanly before advancing to frame_id.
        if (frame_id > 0 && findNearestSnapFrameImpl(frame_id) <= 10) {
            static_cast<void>(_vd->getFrame(0, false));
            _last_decoded_frame = 0;
        }
    }

    bool frame_by_frame = true;
    if ((frame_id == 0) ||
        (frame_id >= _total_frame_count - 1) ||
        (frame_id <= _last_decoded_frame) ||
        (frame_id > _last_decoded_frame + 100)) {
        frame_by_frame = false;
    }

    auto raw_bytes = _vd->getFrame(frame_id, frame_by_frame);
    _last_decoded_frame = frame_id;

    return DecodedMediaFrame{
            .pixels = std::move(raw_bytes),
            .image_size = ImageSize{.width = 0, .height = 0},
            .bit_depth = MediaStorage::BitDepth::Bit8};
}

std::string VideoMediaStorage::getFrameIDImpl(int frame_id) {
    return std::to_string(frame_id);
}

int VideoMediaStorage::getFrameIndexFromNumberImpl(int frame_id) {
    return frame_id;
}

int VideoMediaStorage::findNearestSnapFrameImpl(int frame_id) const {
    if (!_vd) {
        return frame_id;
    }
    return static_cast<int>(_vd->nearest_iframe(frame_id));
}

std::optional<MediaStorageWrapper> VideoMediaStorage::cloneForWorkerImpl(
        std::string const & source_filename,
        MediaDisplayFormat format) const {
    std::string const & target_path = !source_filename.empty() ? source_filename : _loaded_path;
    if (target_path.empty()) {
        return std::nullopt;
    }

    VideoMediaStorage fresh;
    auto meta = fresh.loadMediaImpl(target_path, format);
    if (!meta.has_value()) {
        return std::nullopt;
    }
    return MediaStorageWrapper{std::move(fresh)};
}

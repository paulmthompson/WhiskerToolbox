/**
 * @file MediaStorageWrapper.cpp
 * @brief Non-template implementation of `MediaStorageWrapper`.
 */

#include "Media/storage/MediaStorageWrapper.hpp"

#include "Media/storage/EmptyMediaStorage.hpp"

MediaStorageWrapper::MediaStorageWrapper()
    : _impl(std::make_shared<StorageModel<EmptyMediaStorage>>(EmptyMediaStorage{})) {}

bool MediaStorageWrapper::isValid() const noexcept {
    return _impl != nullptr;
}

bool MediaStorageWrapper::isShared() const noexcept {
    return _impl != nullptr && _impl.use_count() > 1;
}

std::shared_ptr<void const> MediaStorageWrapper::sharedStorage() const noexcept {
    return _impl;
}

MediaStorageType MediaStorageWrapper::getStorageType() const noexcept {
    return _impl ? _impl->getStorageType() : MediaStorageType::Empty;
}

int MediaStorageWrapper::getTotalFrameCount() const noexcept {
    return _impl ? _impl->getTotalFrameCount() : 0;
}

std::optional<MediaLoadMetadata> MediaStorageWrapper::loadMedia(
        std::string const & path,
        MediaDisplayFormat format) {
    return _impl ? _impl->loadMedia(path, format) : std::nullopt;
}

std::optional<DecodedMediaFrame> MediaStorageWrapper::loadFrame(
        int frame_id,
        MediaDisplayFormat format) {
    return _impl ? _impl->loadFrame(frame_id, format) : std::nullopt;
}

void MediaStorageWrapper::onDisplayFormatChanged(MediaDisplayFormat format) {
    if (_impl) {
        _impl->onDisplayFormatChanged(format);
    }
}

std::string MediaStorageWrapper::getFrameID(int frame_id) const {
    return _impl ? _impl->getFrameID(frame_id) : std::string{};
}

int MediaStorageWrapper::getFrameIndexFromNumber(int frame_id) const {
    return _impl ? _impl->getFrameIndexFromNumber(frame_id) : 0;
}

int MediaStorageWrapper::findNearestSnapFrame(int frame_id) const {
    return _impl ? _impl->findNearestSnapFrame(frame_id) : frame_id;
}

std::optional<MediaStorageWrapper> MediaStorageWrapper::cloneForWorker(
        std::string const & source_filename,
        MediaDisplayFormat format) const {
    if (!_impl) {
        return std::nullopt;
    }
    auto cloned = _impl->cloneForWorker(source_filename, format);
    if (!cloned) {
        return std::nullopt;
    }
    return MediaStorageWrapper{std::move(cloned)};
}

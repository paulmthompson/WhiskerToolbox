
/**
 * @file Media_Data.cpp
 * @brief Implementation of `MediaData` caching, format management, and storage delegation.
 */
#include "Media/Media_Data.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Media/storage/InMemoryMediaStorage.hpp"
#ifdef ENABLE_OPENCV
#include "OpenCVImageProcessor.hpp"
#endif

#include <algorithm>
#include <utility>

MediaData::MediaData() {
    _initImageProcessor();
}

MediaData::MediaData(MediaStorageWrapper storage)
    : _storage(std::move(storage)) {
    _totalFrameCount = _storage.getTotalFrameCount();
    if (auto const * mem = _storage.tryGetAs<InMemoryMediaStorage>()) {
        _bit_depth = mem->bitDepth();
        ImageSize const sz = mem->imageSize();
        if (sz.width > 0 && sz.height > 0) {
            _width = sz.width;
            _height = sz.height;
        }
    }
    _resizeDataStorage();
    _initImageProcessor();
}

MediaData::~MediaData() = default;

void MediaData::_initImageProcessor() {
#ifdef ENABLE_OPENCV
    // Register OpenCV processor
    static bool opencv_registered = false;
    if (!opencv_registered) {
        ImageProcessing::registerOpenCVProcessor();
        opencv_registered = true;
    }

    // Default to OpenCV processor
    setImageProcessor("opencv");
    _identity.edit_version = 1U;
#endif
}

MediaData::MediaType MediaData::getMediaType() const {
    switch (_storage.getStorageType()) {
        case MediaStorageType::Empty:
        case MediaStorageType::Video:
            return MediaType::Video;
        case MediaStorageType::InMemory:
        case MediaStorageType::Images:
            return MediaType::Images;
        case MediaStorageType::HDF5:
            return MediaType::HDF5;
    }
    return MediaType::Video;
}

std::shared_ptr<MediaData> MediaData::cloneForWorker() const {
    auto cloned_storage = _storage.cloneForWorker(_filename, _format);
    if (!cloned_storage.has_value()) {
        return nullptr;
    }

    auto clone = std::make_shared<MediaData>(std::move(*cloned_storage));
    clone->_filename = _filename;
    clone->_format = _format;
    clone->_display_format_bytes = _display_format_bytes;
    clone->_width = _width;
    clone->_height = _height;
    clone->_bit_depth = _bit_depth;
    if (clone->_totalFrameCount == 0 && _totalFrameCount > 0) {
        clone->_totalFrameCount = _totalFrameCount;
    }
    clone->_resizeDataStorage();
    clone->_last_loaded_frame = -1;
    clone->_last_processed_frame = -1;
    if (_time_frame) {
        clone->setTimeFrame(_time_frame);
    }
    if (!_processor_name.empty()) {
        clone->setImageProcessor(_processor_name);
    }
    clone->_identity.edit_version = 1U;
    return clone;
}

void MediaData::bindContainerIdentity(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version) noexcept {
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

EntityId MediaData::bindDetachedPreview(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    EntityId const clock_id = clock_entity_id.isValid()
                                      ? clock_entity_id
                                      : (_time_frame ? _time_frame->containerId() : EntityId{0});
    return registerDetachedPreviewContainer(_identity, registry, DataTraits::dm_data_type, clock_id);
}

void MediaData::setFormat(DisplayFormat const format) {
    bool const changed = (_format != format);
    if (changed) {
        _identity.bumpVersion();
    }
    _format = format;
    switch (_format) {
        case DisplayFormat::Gray:
            _display_format_bytes = 1;
            break;
        case DisplayFormat::Color:
            _display_format_bytes = 4;
            break;
    }
    _storage.onDisplayFormatChanged(_format);
    _resizeDataStorage();
    if (changed) {
        _last_loaded_frame = -1;
        _last_processed_frame = -1;
    }
}

void MediaData::updateHeight(int const height) {
    if (_height != height) {
        _identity.bumpVersion();
    }
    _height = height;
    _resizeDataStorage();
}

void MediaData::updateWidth(int const width) {
    if (_width != width) {
        _identity.bumpVersion();
    }
    _width = width;
    _resizeDataStorage();
}

void MediaData::LoadMedia(std::string const & name) {
    _loadMediaFromStorage(name);
    _identity.bumpVersion();
}

void MediaData::LoadFrame(int const frame_id) {
    _loadFrameFromStorage(frame_id);

    _last_loaded_frame = frame_id;
}

void MediaData::_loadMediaFromStorage(std::string const & name) {
    _filename = name;
    auto meta = _storage.loadMedia(name, _format);
    if (!meta.has_value()) {
        return;
    }
    if (meta->has_dimensions && meta->image_size.width > 0 && meta->image_size.height > 0) {
        _width = meta->image_size.width;
        _height = meta->image_size.height;
    }
    _bit_depth = meta->bit_depth;
    _totalFrameCount = meta->total_frame_count;
    _resizeDataStorage();
    _last_loaded_frame = -1;
    _last_processed_frame = -1;
}

void MediaData::_loadFrameFromStorage(int const frame_id) {
    auto frame = _storage.loadFrame(frame_id, _format);
    if (!frame.has_value()) {
        return;
    }
    _applyDecodedFrame(std::move(*frame));
}

void MediaData::_applyDecodedFrame(DecodedMediaFrame && frame) {
    bool dims_changed = false;
    if (frame.image_size.width > 0 && frame.image_size.height > 0) {
        if (_width != frame.image_size.width || _height != frame.image_size.height) {
            _width = frame.image_size.width;
            _height = frame.image_size.height;
            dims_changed = true;
        }
    }

    _bit_depth = frame.bit_depth;
    _rawData = std::move(frame.pixels);

    auto const expected_size = static_cast<std::size_t>(_height) *
                               static_cast<std::size_t>(_width) *
                               static_cast<std::size_t>(_display_format_bytes);
    if (_bit_depth == BitDepth::Bit8) {
        if (!MediaStorage::is8Bit(_processedData) ||
            std::get<MediaStorage::ImageData8>(_processedData).size() != expected_size) {
            _processedData = MediaStorage::ImageData8(expected_size);
        }
    } else {
        if (!MediaStorage::is32Bit(_processedData) ||
            std::get<MediaStorage::ImageData32>(_processedData).size() != expected_size) {
            _processedData = MediaStorage::ImageData32(expected_size);
        }
    }

    if (dims_changed || _temp_8bit_buffer.size() != expected_size) {
        _temp_8bit_buffer.resize(expected_size);
        _temp_32bit_buffer.resize(expected_size);
    }

    _last_processed_frame = -1;
}

std::vector<uint8_t> const & MediaData::getRawData8(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }

    if (MediaStorage::is8Bit(_rawData)) {
        return std::get<MediaStorage::ImageData8>(_rawData);
    } else {
        // Convert from 32-bit to 8-bit
        auto const & float_data = std::get<MediaStorage::ImageData32>(_rawData);
        _convertTo8Bit(float_data, _temp_8bit_buffer);
        return _temp_8bit_buffer;
    }
}

std::vector<float> const & MediaData::getRawData32(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }

    if (MediaStorage::is32Bit(_rawData)) {
        return std::get<MediaStorage::ImageData32>(_rawData);
    } else {
        // Convert from 8-bit to 32-bit
        auto const & uint8_data = std::get<MediaStorage::ImageData8>(_rawData);
        _convertTo32Bit(uint8_data, _temp_32bit_buffer);
        return _temp_32bit_buffer;
    }
}

MediaData::DataStorage const & MediaData::getRawDataVariant(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }
    return _rawData;
}

std::vector<uint8_t> MediaData::getProcessedData8(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }

    if (_last_processed_frame != _last_loaded_frame) {
        _processData();
    }

    if (MediaStorage::is8Bit(_processedData)) {
        return std::get<MediaStorage::ImageData8>(_processedData);
    } else {
        // Convert from 32-bit to 8-bit
        auto const & float_data = std::get<MediaStorage::ImageData32>(_processedData);
        std::vector<uint8_t> result;
        _convertTo8Bit(float_data, result);
        return result;
    }
}

std::vector<float> MediaData::getProcessedData32(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }

    if (_last_processed_frame != _last_loaded_frame) {
        _processData();
    }

    if (MediaStorage::is32Bit(_processedData)) {
        return std::get<MediaStorage::ImageData32>(_processedData);
    } else {
        // Convert from 8-bit to 32-bit
        auto const & uint8_data = std::get<MediaStorage::ImageData8>(_processedData);
        std::vector<float> result;
        _convertTo32Bit(uint8_data, result);
        return result;
    }
}

MediaData::DataStorage MediaData::getProcessedDataVariant(int const frame_number) {
    if (frame_number != _last_loaded_frame) {
        LoadFrame(frame_number);
    }

    if (_last_processed_frame != _last_loaded_frame) {
        _processData();
    }

    return _processedData;
}

void MediaData::setRawData(MediaStorage::ImageData8 data) {
    _bit_depth = BitDepth::Bit8;
    _rawData = std::move(data);
    // Only resize processed data to match the new bit depth, don't touch _rawData
    if (MediaStorage::is32Bit(_processedData)) {
        int const new_size = _height * _width * _display_format_bytes;
        _processedData = MediaStorage::ImageData8(static_cast<size_t>(new_size));
    }
    // Invalidate processed data since raw data changed
    _last_processed_frame = -1;
    _identity.bumpVersion();
}

void MediaData::setRawData(MediaStorage::ImageData32 data) {
    _bit_depth = BitDepth::Bit32;
    _rawData = std::move(data);
    // Only resize processed data to match the new bit depth, don't touch _rawData
    if (MediaStorage::is8Bit(_processedData)) {
        int const new_size = _height * _width * _display_format_bytes;
        _processedData = MediaStorage::ImageData32(static_cast<size_t>(new_size));
    }
    // Invalidate processed data since raw data changed
    _last_processed_frame = -1;
    _identity.bumpVersion();
}


// ImageProcessor-based methods
bool MediaData::setImageProcessor(std::string const & processor_name) {
    auto new_processor = ImageProcessing::ProcessorRegistry::createProcessor(processor_name);
    if (new_processor) {
        _image_processor = std::move(new_processor);
        _processor_name = processor_name;
        _identity.bumpVersion();
        // Reprocess data with new processor
        if (_last_loaded_frame != -1) {
            _processData();
            notifyObservers();
        }
        return true;
    }
    return false;
}

std::string MediaData::getImageProcessorName() const {
    return _processor_name;
}

void MediaData::addProcessingStep(std::string const & key, std::function<void(void *)> processor) {
    if (_image_processor) {
        _image_processor->addProcessingStep(key, std::move(processor));
        _identity.bumpVersion();
        _processData();
        notifyObservers();
    }
}

void MediaData::removeProcessingStep(std::string const & key) {
    if (_image_processor && _image_processor->hasProcessingStep(key)) {
        _image_processor->removeProcessingStep(key);
        _identity.bumpVersion();
        _processData();
        notifyObservers();
    }
}

void MediaData::clearProcessingSteps() {
    if (_image_processor) {
        bool const had_steps = _image_processor->getProcessingStepCount() > 0;
        _image_processor->clearProcessingSteps();
        if (had_steps) {
            _identity.bumpVersion();
        }
        _processData();
        notifyObservers();
    }
}

bool MediaData::hasProcessingStep(std::string const & key) const {
    return _image_processor ? _image_processor->hasProcessingStep(key) : false;
}

std::optional<TimeFrameInterval> MediaData::storageTimeBounds() const noexcept {
    int const count = getTotalFrameCount();
    if (count <= 0) {
        return std::nullopt;
    }
    return TimeFrameInterval{
            TimeFrameIndex{0},
            TimeFrameIndex{static_cast<std::int64_t>(count - 1)}};
}

size_t MediaData::getProcessingStepCount() const {
    return _image_processor ? _image_processor->getProcessingStepCount() : 0;
}

void MediaData::setBitDepth(BitDepth depth) {
    if (_bit_depth != depth) {
        _bit_depth = depth;
        _identity.bumpVersion();
        _resizeDataStorage();
        // Invalidate processed data since bit depth changed
        _last_processed_frame = -1;
    }
}

void MediaData::_processData() {
    _processedData = _rawData;// Copy raw data to processed data

    // Use ImageProcessor system if available
    if (_image_processor && _image_processor->getProcessingStepCount() > 0) {
        // No conversion needed! Both use the same MediaStorage::ImageDataVariant type
        _processedData = _image_processor->processImage(_processedData, getImageSize());
    }

    _last_processed_frame = _last_loaded_frame;
}

void MediaData::_convertTo8Bit(MediaStorage::ImageData32 const & source, MediaStorage::ImageData8 & target) {
    target.resize(source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        // Clamp to [0, 255] range and convert to uint8_t
        float const clamped = std::max(0.0f, std::min(255.0f, source[i]));
        target[i] = static_cast<uint8_t>(clamped);
    }
}

void MediaData::_convertTo32Bit(MediaStorage::ImageData8 const & source, MediaStorage::ImageData32 & target) {
    target.resize(source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        target[i] = static_cast<float>(source[i]);
    }
}

void MediaData::_resizeDataStorage() {
    int const new_size = _height * _width * _display_format_bytes;

    // Only resize if size or bit depth has actually changed
    bool needs_resize = false;

    if (_bit_depth == BitDepth::Bit8) {
        if (!MediaStorage::is8Bit(_rawData) || std::get<MediaStorage::ImageData8>(_rawData).size() != static_cast<size_t>(new_size)) {
            _rawData = MediaStorage::ImageData8(static_cast<size_t>(new_size));
            needs_resize = true;
        }
        if (!MediaStorage::is8Bit(_processedData) || std::get<MediaStorage::ImageData8>(_processedData).size() != static_cast<size_t>(new_size)) {
            _processedData = MediaStorage::ImageData8(static_cast<size_t>(new_size));
            needs_resize = true;
        }
    } else {
        if (!MediaStorage::is32Bit(_rawData) || std::get<MediaStorage::ImageData32>(_rawData).size() != static_cast<size_t>(new_size)) {
            _rawData = MediaStorage::ImageData32(static_cast<size_t>(new_size));
            needs_resize = true;
        }
        if (!MediaStorage::is32Bit(_processedData) || std::get<MediaStorage::ImageData32>(_processedData).size() != static_cast<size_t>(new_size)) {
            _processedData = MediaStorage::ImageData32(static_cast<size_t>(new_size));
            needs_resize = true;
        }
    }

    // Only resize temp buffers if something actually changed
    if (needs_resize) {
        _temp_8bit_buffer.resize(static_cast<size_t>(new_size));
        _temp_32bit_buffer.resize(static_cast<size_t>(new_size));
    }
}

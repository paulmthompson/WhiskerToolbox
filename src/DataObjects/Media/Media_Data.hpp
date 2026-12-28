/**
 * @file Media_Data.hpp
 * @brief Media container facade managing frame caching, display format, image processing,
 *        temporal binding, and a type-erased `MediaStorageWrapper` backend.
 *
 * `MediaData` owns the active frame cache (`_rawData` / `_processedData`), bit-depth
 * conversion buffers, optional `ImageProcessor` chain, `TimeFrame` association, and
 * `ContainerIdentity`, while delegating media indexing, per-frame decoding, keyframe
 * snap queries, and worker-thread handle cloning to `MediaStorageWrapper`.
 *
 * @note Public header intentionally excludes codec and file-format headers (`ffmpeg_wrapper`,
 *       OpenCV, HDF5) and conditional feature macros (`ENABLE_*`).
 */
#ifndef NEURALYZER_MEDIA_DATA_HPP
#define NEURALYZER_MEDIA_DATA_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/ContainerIdentity.hpp"
#include "ImageProcessor.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "MediaStorage.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class MediaData final : public ObserverData {
public:
    /**
     * @brief Compile-time container traits conforming to `Neuralyzer::TypeTraits::HasDataTraits`.
     */
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<MediaData, MediaStorage::ImageDataVariant> {
        static constexpr std::string_view type_name{"MediaData"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Media;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = false;
        static constexpr bool is_spatial = false;
    };

    enum class MediaType {
        Video,
        Images,
        HDF5
    };

    // Use shared MediaStorage types
    using BitDepth = MediaStorage::BitDepth;
    using DataStorage = MediaStorage::ImageDataVariant;
    using DisplayFormat = MediaDisplayFormat;

    MediaData();

    /**
     * @brief Construct a `MediaData` container backed by @p storage.
     */
    explicit MediaData(MediaStorageWrapper storage);

    ~MediaData();

    MediaData(MediaData const &) = delete;
    MediaData & operator=(MediaData const &) = delete;
    MediaData(MediaData &&) noexcept = default;
    MediaData & operator=(MediaData &&) noexcept = default;

    /**
     * @brief Return the underlying storage backend category.
     */
    [[nodiscard]] MediaStorageType getStorageType() const noexcept {
        return _storage.getStorageType();
    }

    /**
     * @brief Read-only access to the type-erased storage backend wrapper.
     */
    [[nodiscard]] MediaStorageWrapper const & storage() const noexcept {
        return _storage;
    }

    /**
     * @brief Mutable access to the type-erased storage backend wrapper.
     */
    [[nodiscard]] MediaStorageWrapper & mutableStorage() noexcept {
        return _storage;
    }

    /**
     * @brief Get the media type of this instance
     * @return The MediaType enum value
     */
    [[nodiscard]] MediaType getMediaType() const;

    [[nodiscard]] std::string getFilename() const { return _filename; }
    void setFilename(std::string const & filename) {
        if (_filename != filename) {
            _filename = filename;
            _identity.bumpVersion();
        }
    }

    void setFormat(DisplayFormat format);

    [[nodiscard]] DisplayFormat getFormat() const { return _format; }

    [[nodiscard]] int getHeight() const { return _height; }
    [[nodiscard]] int getWidth() const { return _width; }
    [[nodiscard]] ImageSize getImageSize() const { return ImageSize{.width = _width, .height = _height}; }

    void updateHeight(int height);

    void updateWidth(int width);

    [[nodiscard]] int getTotalFrameCount() const { return _totalFrameCount; }
    void setTotalFrameCount(int total_frame_count) {
        if (_totalFrameCount != total_frame_count) {
            _totalFrameCount = total_frame_count;
            _identity.bumpVersion();
        }
    }

    // ========== Bit Depth Management ==========

    /**
     * @brief Get the current bit depth of the media data
     * @return Current BitDepth enum value
     */
    [[nodiscard]] BitDepth getBitDepth() const { return _bit_depth; }

    /**
     * @brief Set the bit depth (can be used to override auto-detected depth)
     * @param depth The desired bit depth
     */
    void setBitDepth(BitDepth depth);

    /**
     * @brief Check if the media data is using 8-bit storage
     * @return true if using 8-bit, false if using 32-bit float
     */
    [[nodiscard]] bool is8Bit() const { return MediaStorage::is8Bit(_rawData); }

    /**
     * @brief Check if the media data is using 32-bit float storage
     * @return true if using 32-bit float, false if using 8-bit
     */
    [[nodiscard]] bool is32Bit() const { return MediaStorage::is32Bit(_rawData); }

    /**
     * @brief Open or index media from a file or directory path via the storage backend.
     *
     * Delegates media loading to `MediaStorageWrapper::loadMedia()`, refreshes cached
     * dimensions/bit depth/frame count, resets the active frame cache, and advances `version()`.
     *
     * @param name Filesystem path to the media file or directory.
     */
    void LoadMedia(std::string const & name);

    /**
     * @brief Decode a single frame from the storage backend into the active raw frame buffer.
     *
     * Updates cached raw pixels and dimensions without advancing `version()`.
     *
     * @param frame_id Zero-based frame index to decode.
     */
    void LoadFrame(int frame_id);

    [[nodiscard]] std::string GetFrameID(int frame_id) const {
        return _storage.getFrameID(frame_id);
    }

    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const {
        return _storage.getFrameIndexFromNumber(frame_id);
    }

    /**
     * @brief Return the nearest fast-seek (e.g., keyframe) index to @p frame_id.
     */
    [[nodiscard]] int findNearestSnapFrame(int frame_id) const {
        return _storage.findNearestSnapFrame(frame_id);
    }

    /**
     * @brief Clone this media container with an independent backend handle for worker-thread decoding.
     *
     * Copies display format, dimensions, frame count, `TimeFrame`, and active image processor
     * name onto a freshly initialized `MediaData` with `version() == 1`. Returns `nullptr` if
     * the underlying storage backend cannot be cloned independently.
     */
    [[nodiscard]] std::shared_ptr<MediaData> cloneForWorker() const;

    // ========== Data Access Methods ==========

    /**
     * @brief Get raw data as uint8_t (for 8-bit data or converted from 32-bit)
     * @param frame_number Frame number to load
     * @return Reference to uint8_t vector
     */
    std::vector<uint8_t> const & getRawData8(int frame_number);

    /**
     * @brief Get raw data as float (for 32-bit data or converted from 8-bit)
     * @param frame_number Frame number to load
     * @return Reference to float vector
     */
    std::vector<float> const & getRawData32(int frame_number);

    /**
     * @brief Get processed data as uint8_t (for 8-bit data or converted from 32-bit)
     * @param frame_number Frame number to load
     * @return Copy of uint8_t vector (since processing may modify it)
     */
    std::vector<uint8_t> getProcessedData8(int frame_number);

    /**
     * @brief Get processed data as float (for 32-bit data or converted from 8-bit)
     * @param frame_number Frame number to load
     * @return Copy of float vector (since processing may modify it)
     */
    std::vector<float> getProcessedData32(int frame_number);

    /**
     * @brief Get raw data as variant (native format)
     * @param frame_number Frame number to load
     * @return DataStorage variant containing the raw data
     */
    DataStorage const & getRawDataVariant(int frame_number);

    /**
     * @brief Get processed data as variant (native format)
     * @param frame_number Frame number to load
     * @return DataStorage variant containing the processed data
     */
    DataStorage getProcessedDataVariant(int frame_number);

    /**
     * @brief Legacy method - get raw data (defaults to 8-bit behavior for compatibility)
     * @param frame_number Frame number to load
     * @return Reference to uint8_t vector
     */
    std::vector<uint8_t> const & getRawData(int frame_number) { return getRawData8(frame_number); }

    /**
     * @brief Legacy method - get processed data (defaults to 8-bit behavior for compatibility)
     * @param frame_number Frame number to load
     * @return Copy of uint8_t vector
     */
    std::vector<uint8_t> getProcessedData(int frame_number) { return getProcessedData8(frame_number); }

    /**
     * @brief Set raw data from uint8_t vector
     * @param data The 8-bit data to set
     */
    void setRawData(MediaStorage::ImageData8 data);

    /**
     * @brief Set raw data from float vector (normalized to 0-255 range)
     * @param data The 32-bit float data to set
     */
    void setRawData(MediaStorage::ImageData32 data);

    // Image processing methods using ImageProcessor system
    /**
     * @brief Set the image processor backend (e.g., "opencv", "simd", etc.)
     * @param processor_name Name of the registered processor
     * @return true if the processor was successfully set, false otherwise
     */
    bool setImageProcessor(std::string const & processor_name);

    /**
     * @brief Get the current image processor backend name
     * @return Name of the current processor, or empty string if none set
     */
    std::string getImageProcessorName() const;

    /**
     * @brief Add a processing step using the current processor
     * @param key Unique identifier for the processing step
     * @param processor Generic processing function
     */
    void addProcessingStep(std::string const & key, std::function<void(void *)> processor);

    /**
     * @brief Remove a processing step
     * @param key Identifier of the processing step to remove
     */
    void removeProcessingStep(std::string const & key);

    /**
     * @brief Clear all processing steps
     */
    void clearProcessingSteps();

    /**
     * @brief Check if a processing step exists
     * @param key Identifier to check
     * @return true if the step exists, false otherwise
     */
    bool hasProcessingStep(std::string const & key) const;

    /**
     * @brief Get the number of processing steps
     * @return Number of steps in the processing chain
     */
    size_t getProcessingStepCount() const;

    // ========== Time Frame ==========

    /**
     * @brief Set the time frame
     * 
     * @param time_frame The time frame to set
     */
    void setTimeFrame(std::shared_ptr<TimeFrame> time_frame) { _time_frame = std::move(time_frame); }

    [[nodiscard]] std::shared_ptr<TimeFrame> getTimeFrame() const { return _time_frame; }

    /**
     * @brief Return the inclusive `[0, getTotalFrameCount() - 1]` storage `TimeFrameIndex` bounds,
     *        or `std::nullopt` when `getTotalFrameCount() <= 0`.
     */
    [[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const noexcept;

    /**
     * @brief Monotonically increasing 1-based revision counter incremented on media/processor mutations.
     *
     * @note Starts at 1 on newly constructed MediaData (`0` is reserved for invalid/uninitialized
     *       version slots). Lazy frame decoding (`LoadFrame` / `getRawData*`) does not advance version().
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    [[nodiscard]] static constexpr DM_DataType dmDataType() noexcept {
        return DataTraits::dm_data_type;
    }

    void bindContainerIdentity(std::shared_ptr<EntityRegistry> const & registry,
                               EntityId container_id,
                               std::uint32_t synced_version = 0U) noexcept;

    [[nodiscard]] EntityId bindDetachedPreview(
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId clock_entity_id = EntityId{0});

private:
    MediaStorageWrapper _storage;
    std::string _filename;
    int _totalFrameCount = 0;

    int _height = 480;
    int _width = 640;
    DisplayFormat _format = DisplayFormat::Gray;
    int _display_format_bytes = 1;

    // Bit depth and data storage
    BitDepth _bit_depth = BitDepth::Bit8;
    DataStorage _rawData;
    DataStorage _processedData;

    // Temporary conversion buffers (to avoid repeated allocations)
    mutable MediaStorage::ImageData8 _temp_8bit_buffer;
    mutable MediaStorage::ImageData32 _temp_32bit_buffer;

    // Flexible processing system
    std::unique_ptr<ImageProcessing::ImageProcessor> _image_processor;
    std::string _processor_name;

    int _last_loaded_frame = -1;
    int _last_processed_frame = -1;

    std::shared_ptr<TimeFrame> _time_frame{nullptr};
    ContainerIdentity _identity{};

    void _initImageProcessor();
    void _loadMediaFromStorage(std::string const & name);
    void _loadFrameFromStorage(int frame_id);
    void _applyDecodedFrame(DecodedMediaFrame && frame);
    void _processData();

    // Helper methods for data conversion
    static void _convertTo8Bit(MediaStorage::ImageData32 const & source, MediaStorage::ImageData8 & target);
    static void _convertTo32Bit(MediaStorage::ImageData8 const & source, MediaStorage::ImageData32 & target);

    // Helper to resize data storage based on current format and bit depth
    void _resizeDataStorage();
};

#endif// NEURALYZER_MEDIA_DATA_HPP

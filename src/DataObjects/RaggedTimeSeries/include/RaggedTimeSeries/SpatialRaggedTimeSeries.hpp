/**
 * @file SpatialRaggedTimeSeries.hpp
 * @brief Spatial canvas metadata mixin (`ImageSize`) over `RaggedTimeSeries<TData>`.
 *
 * 2D spatial ragged containers share a single canvas `ImageSize` describing the coordinate
 * space of their stored geometry entries, whereas non-spatial ragged containers do not carry
 * canvas dimensions. Separating `ImageSize` into this thin derived template keeps
 * `RaggedTimeSeries<TData>` independent of `NEURALYZER_GEOMETRY` while propagating canvas
 * dimensions automatically across views, copies, and materialization via `copyMetadataFrom()`.
 *
 * @note Owns canvas `ImageSize` storage and revision bumping on `setImageSize()`;
 *       geometry-specific coordinate rescaling remains in concrete derived types.
 */

#ifndef SPATIAL_RAGGED_TIME_SERIES_HPP
#define SPATIAL_RAGGED_TIME_SERIES_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "RaggedTimeSeries/RaggedTimeSeries.hpp"

#include <concepts>
#include <memory>
#include <ranges>
#include <unordered_set>
#include <utility>

/**
 * @brief Ragged time series base for 2D spatial data sharing a common canvas `ImageSize`.
 *
 * @tparam TData Spatial payload type stored in each entry (e.g., `Point2D<float>`, `Line2D`, `Mask2D`).
 */
template<typename TData>
class SpatialRaggedTimeSeries : public RaggedTimeSeries<TData> {
public:
    SpatialRaggedTimeSeries() = default;
    ~SpatialRaggedTimeSeries() override = default;

    SpatialRaggedTimeSeries(SpatialRaggedTimeSeries &&) = default;
    SpatialRaggedTimeSeries & operator=(SpatialRaggedTimeSeries &&) noexcept = default;
    SpatialRaggedTimeSeries(SpatialRaggedTimeSeries const &) = delete;
    SpatialRaggedTimeSeries & operator=(SpatialRaggedTimeSeries const &) = delete;

    using RaggedTimeSeries<TData>::RaggedTimeSeries;

    // ========== Image Size ==========

    /**
     * @brief Get the canvas image size associated with this spatial series.
     */
    [[nodiscard]] ImageSize getImageSize() const noexcept {
        return _image_size;
    }

    /**
     * @brief Set the canvas image size for this spatial series.
     *
     * Bumps the container's monotonic `version()` when @p image_size differs from
     * the current image size; setting the existing image size is a no-op.
     */
    void setImageSize(ImageSize const & image_size) {
        if (_image_size == image_size) {
            return;
        }
        _image_size = image_size;
        this->_identity.bumpVersion();
    }

    /**
     * @brief Propagate derived spatial metadata during view creation, copying, and materialization.
     */
    void copyMetadataFrom(SpatialRaggedTimeSeries const & other) noexcept {
        _image_size = other._image_size;
    }

    // ========== Metadata-Preserving Copy & Lazy Factories ==========

    /**
     * @brief Create a filtered owning copy preserving canvas `ImageSize` and `TimeFrame`.
     */
    [[nodiscard]] SpatialRaggedTimeSeries<TData> createFilteredCopy(
            std::unordered_set<EntityId> const & entity_ids) const {
        SpatialRaggedTimeSeries<TData> result;
        result._image_size = _image_size;
        result.setTimeFrame(this->_time_frame);

        for (size_t i = 0; i < this->_storage.size(); ++i) {
            EntityId const eid = this->_storage.getEntityId(i);
            if (entity_ids.contains(eid)) {
                result.addEntryAtTime(
                        this->_storage.getTime(i),
                        this->_storage.getData(i),
                        eid,
                        NotifyObservers::No);
            }
        }
        result._identity.edit_version = 1U;
        return result;
    }

    /**
     * @brief Create a time-range owning copy preserving canvas `ImageSize` and `TimeFrame`.
     */
    [[nodiscard]] SpatialRaggedTimeSeries<TData> createTimeRangeCopy(
            TimeFrameIndex start_time,
            TimeFrameIndex end_time) const {
        SpatialRaggedTimeSeries<TData> result;
        result._image_size = _image_size;
        result.setTimeFrame(this->_time_frame);

        for (size_t i = 0; i < this->_storage.size(); ++i) {
            TimeFrameIndex const time = this->_storage.getTime(i);
            if (time >= start_time && time <= end_time) {
                result.addEntryAtTime(
                        time,
                        this->_storage.getData(i),
                        this->_storage.getEntityId(i),
                        NotifyObservers::No);
            }
        }
        result._identity.edit_version = 1U;
        return result;
    }

    /**
     * @brief Create a lazy spatial ragged time series from a random-access view with canvas `ImageSize`.
     */
    template<typename Derived = SpatialRaggedTimeSeries<TData>,
             std::ranges::random_access_range ViewType>
        requires std::derived_from<Derived, SpatialRaggedTimeSeries<TData>>
    [[nodiscard]] static std::shared_ptr<Derived> createFromView(
            ViewType view,
            std::shared_ptr<TimeFrame> time_frame,
            ImageSize image_size = ImageSize{}) {
        auto result = RaggedTimeSeries<TData>::template createFromView<Derived>(
                std::move(view), std::move(time_frame));
        result->_image_size = image_size;
        return result;
    }

    /**
     * @brief Materialize storage into an owning `SpatialRaggedTimeSeries<TData>` preserving `ImageSize`.
     */
    [[nodiscard]] std::shared_ptr<SpatialRaggedTimeSeries<TData>> materialize() const {
        return this->template _materializeAs<SpatialRaggedTimeSeries<TData>>();
    }

protected:
    /// Canvas dimensions shared by all spatial entries in this container
    ImageSize _image_size;
};

#endif// SPATIAL_RAGGED_TIME_SERIES_HPP

/**
 * @file RaggedTimeSeriesBuilder.hpp
 * @brief Scoped move-only RAII builder for zero-copy 1-by-1 unbound `RaggedTimeSeries` construction.
 *
 * Accumulates `(TimeFrameIndex, ElementType)` entries directly into an `OwningRaggedStorage`
 * before a container is attached to a `TimeFrame`, `EntityRegistry`, or observer list, skipping
 * per-element observer checks, registry locks, version bumps, and cache invalidations. Calling
 * `std::move(builder).build()` transfers the staged storage into a finalized
 * `std::shared_ptr<Derived>` in $O(1)$ with zero payload copies, confining raw storage
 * `TimeFrameIndex` ingestion to construction time while live containers use physical `ClockTicks`.
 *
 * @note Owns staging `OwningRaggedStorage` prior to container finalization; carries no
 *       `EntityRegistry`, observer, or spatial metadata concepts.
 */

#ifndef RAGGED_TIME_SERIES_BUILDER_HPP
#define RAGGED_TIME_SERIES_BUILDER_HPP

#include "RaggedTimeSeries/RaggedTimeSeries.hpp"
#include "RaggedTimeSeries/storage/OwningRaggedStorage.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

/**
 * @brief Scoped RAII builder for zero-copy 1-by-1 unbound construction of `RaggedTimeSeries` derivatives.
 *
 * Accumulates `(TimeFrameIndex, ElementType)` entries directly into an `OwningRaggedStorage`
 * without per-element observer checks, `EntityRegistry` locks, revision bumps, or storage-cache
 * invalidations, then transfers ownership into a finalized `std::shared_ptr<Derived>` in $O(1)$
 * via `std::move(builder).build()`. Raw `TimeFrameIndex` ingestion is confined to this builder so
 * live, clock-bound containers can enforce physical `ClockTicks` boundaries.
 *
 * @tparam Derived Concrete `RaggedTimeSeries`-derived container type.
 * @note Owns staging `OwningRaggedStorage` prior to container finalization; carries no `EntityRegistry`,
 *       observer, or spatial metadata concepts.
 */
template<typename Derived>
class RaggedTimeSeriesBuilder {
public:
    using ElementType = typename Derived::ElementType;
    static constexpr bool has_entity_ids = Derived::has_entity_ids;

    RaggedTimeSeriesBuilder() = default;
    RaggedTimeSeriesBuilder(RaggedTimeSeriesBuilder &&) noexcept = default;
    RaggedTimeSeriesBuilder & operator=(RaggedTimeSeriesBuilder &&) noexcept = default;
    RaggedTimeSeriesBuilder(RaggedTimeSeriesBuilder const &) = delete;
    RaggedTimeSeriesBuilder & operator=(RaggedTimeSeriesBuilder const &) = delete;

    /// Pre-allocate contiguous SoA storage capacity for @p capacity entries.
    void reserve(std::size_t capacity) {
        _storage.reserve(capacity);
    }

    /// Number of entries currently staged in this builder.
    [[nodiscard]] std::size_t size() const noexcept {
        return _storage.size();
    }

    /// True iff no entries have been staged yet.
    [[nodiscard]] bool empty() const noexcept {
        return _storage.empty();
    }

    /// Append a single element at storage @p time by copy (assigns `EntityId{0}` when entity-bearing).
    void append(TimeFrameIndex time, ElementType const & data) {
        if constexpr (has_entity_ids) {
            _storage.append(time, data, EntityId{0});
        } else {
            _storage.append(time, data);
        }
    }

    /// Append a single element at storage @p time by move (assigns `EntityId{0}` when entity-bearing).
    void append(TimeFrameIndex time, ElementType && data) {
        if constexpr (has_entity_ids) {
            _storage.append(time, std::move(data), EntityId{0});
        } else {
            _storage.append(time, std::move(data));
        }
    }

    /// Append a single element at storage @p time with an explicit @p entity_id by copy.
    void appendWithEntityId(TimeFrameIndex time, ElementType const & data, EntityId entity_id)
        requires has_entity_ids
    {
        _storage.append(time, data, entity_id);
    }

    /// Append a single element at storage @p time with an explicit @p entity_id by move.
    void appendWithEntityId(TimeFrameIndex time, ElementType && data, EntityId entity_id)
        requires has_entity_ids
    {
        _storage.append(time, std::move(data), entity_id);
    }

    /// Append a contiguous batch of elements at storage @p time by copy.
    void appendBatch(TimeFrameIndex time, std::span<ElementType const> values) {
        if (values.empty()) {
            return;
        }
        if constexpr (has_entity_ids) {
            for (ElementType const & v: values) {
                _storage.append(time, v, EntityId{0});
            }
        } else {
            _storage.appendBatch(time, values);
        }
    }

    /// Append a batch of elements at storage @p time by move.
    void appendBatch(TimeFrameIndex time, std::vector<ElementType> && values) {
        if (values.empty()) {
            return;
        }
        if constexpr (has_entity_ids) {
            for (ElementType & v: values) {
                _storage.append(time, std::move(v), EntityId{0});
            }
        } else {
            _storage.appendBatch(time, std::span<ElementType const>{values});
        }
    }

    /**
     * @brief Finalize staged storage into a `std::shared_ptr<Derived>` in $O(1)$ with zero payload copies.
     *
     * Consumes this builder (`&&`-qualified), wraps the staged `OwningRaggedStorage` directly,
     * attaches optional @p time_frame, initializes the storage cache once, and sets `version() == 1`.
     *
     * @param time_frame Optional `TimeFrame` to bind to the constructed series (`nullptr` for unbound).
     * @return Newly finalized owning container.
     */
    [[nodiscard]] std::shared_ptr<Derived> build(
            std::shared_ptr<TimeFrame> time_frame = nullptr) && {
        auto result = std::make_shared<Derived>();
        auto & base = static_cast<RaggedTimeSeries<ElementType, has_entity_ids> &>(*result);
        base._storage = RaggedStorageWrapper<ElementType, has_entity_ids>(std::move(_storage));
        base._time_frame = std::move(time_frame);
        base._updateStorageCache();
        base._identity.edit_version = 1U;
        return result;
    }

private:
    OwningRaggedStorage<ElementType, has_entity_ids> _storage;
};

#endif// RAGGED_TIME_SERIES_BUILDER_HPP

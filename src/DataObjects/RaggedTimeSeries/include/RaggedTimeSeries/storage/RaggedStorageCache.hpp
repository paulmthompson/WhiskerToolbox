/**
 * @file RaggedStorageCache.hpp
 * @brief Storage type enum, flat time-range alias, and contiguous pointer cache for RaggedTimeSeries backends.
 */

#ifndef RAGGED_STORAGE_CACHE_HPP
#define RAGGED_STORAGE_CACHE_HPP

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstddef>
#include <utility>

/**
 * @brief Storage type enumeration for runtime type identification
 */
enum class RaggedStorageType {
    Owning,///< Owns the data in SoA layout
    View,  ///< References another storage via contiguous slice or sparse indices
    Lazy   ///< Lazy-evaluated range transform
};

/**
 * @brief Sorted flat time-range entry mapping a TimeFrameIndex to its [start, end) slice.
 */
using RaggedTimeRangeEntry = std::pair<TimeFrameIndex, std::pair<size_t, size_t>>;

/**
 * @brief Cache structure for fast-path access to contiguous storage
 *
 * When storage is contiguous (`OwningRaggedStorage` or contiguous `ViewRaggedStorage`),
 * callers can use cached pointers for zero-overhead access. For non-contiguous storage
 * (sparse `ViewRaggedStorage`, `LazyRaggedStorage`), the cache is invalid (`is_contiguous == false`).
 *
 * @tparam TData The data type stored (e.g., `Mask2D`, `Line2D`, `Point2D<float>`)
 */
template<typename TData>
struct RaggedStorageCache {
    TimeFrameIndex const * times_ptr = nullptr;
    TData const * data_ptr = nullptr;
    EntityId const * entity_ids_ptr = nullptr;
    size_t cache_size = 0;
    bool is_contiguous = false;///< True if storage slice is contiguous in memory

    /**
     * @brief Check if the cache is valid for fast-path access
     *
     * Note that an empty owning or contiguous-view storage still has a valid cache
     * (`is_contiguous == true`), with `cache_size == 0`.
     */
    [[nodiscard]] constexpr bool isValid() const noexcept {
        return is_contiguous;
    }

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const noexcept {
        return times_ptr[idx];
    }

    [[nodiscard]] TData const & getData(size_t idx) const noexcept {
        return data_ptr[idx];
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const noexcept {
        return entity_ids_ptr[idx];
    }
};

#endif// RAGGED_STORAGE_CACHE_HPP

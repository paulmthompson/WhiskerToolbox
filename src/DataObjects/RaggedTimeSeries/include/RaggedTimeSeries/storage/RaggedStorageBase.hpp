/**
 * @file RaggedStorageBase.hpp
 * @brief CRTP base class defining the read/lookup contract for RaggedTimeSeries storage backends.
 */

#ifndef RAGGED_STORAGE_BASE_HPP
#define RAGGED_STORAGE_BASE_HPP

#include "RaggedTimeSeries/storage/RaggedStorageCache.hpp"

#include <cstddef>
#include <optional>
#include <utility>

/**
 * @brief CRTP base class for ragged storage implementations
 *
 * Eliminates virtual function overhead on direct storage calls while maintaining
 * a uniform interface across `OwningRaggedStorage`, `ViewRaggedStorage`, and
 * `LazyRaggedStorage`.
 *
 * @tparam Derived The concrete storage implementation type
 * @tparam TData The data type stored (e.g., `Mask2D`, `Line2D`, `Point2D<float>`)
 */
template<typename Derived, typename TData>
class RaggedStorageBase {
public:
    // ========== Size & Bounds ==========

    [[nodiscard]] size_t size() const {
        return static_cast<Derived const *>(this)->sizeImpl();
    }

    [[nodiscard]] bool empty() const {
        return size() == 0;
    }

    // ========== Element Access ==========

    [[nodiscard]] TimeFrameIndex getTime(size_t idx) const {
        return static_cast<Derived const *>(this)->getTimeImpl(idx);
    }

    [[nodiscard]] TData const & getData(size_t idx) const {
        return static_cast<Derived const *>(this)->getDataImpl(idx);
    }

    [[nodiscard]] EntityId getEntityId(size_t idx) const {
        return static_cast<Derived const *>(this)->getEntityIdImpl(idx);
    }

    // ========== EntityId Lookup ==========

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const {
        return static_cast<Derived const *>(this)->findByEntityIdImpl(id);
    }

    // ========== Time-based Access ==========

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return static_cast<Derived const *>(this)->getTimeRangeImpl(time);
    }

    [[nodiscard]] size_t getTimeCount() const {
        return static_cast<Derived const *>(this)->getTimeCountImpl();
    }

    // ========== Storage Type ==========

    [[nodiscard]] RaggedStorageType getStorageType() const {
        return static_cast<Derived const *>(this)->getStorageTypeImpl();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    // ========== Cache Optimization ==========

    [[nodiscard]] RaggedStorageCache<TData> tryGetCache() const {
        return static_cast<Derived const *>(this)->tryGetCacheImpl();
    }

protected:
    ~RaggedStorageBase() = default;

private:
    RaggedStorageBase() = default;
    friend Derived;
};

#endif// RAGGED_STORAGE_BASE_HPP

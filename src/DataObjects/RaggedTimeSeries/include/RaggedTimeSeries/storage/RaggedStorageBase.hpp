/**
 * @file RaggedStorageBase.hpp
 * @brief CRTP base class defining the read/lookup contract for RaggedTimeSeries storage backends.
 *
 * Provides compile-time dispatch over owning, view, and lazy ragged storage backends while
 * gating `EntityId` accessors via `bool WithEntityIds` so non-entity-bearing storage compiles
 * without entity lookup overhead.
 *
 * @note Owns only the static CRTP read contract; concrete memory layouts and mutation rules
 *       belong to each derived storage backend.
 */

#ifndef RAGGED_STORAGE_BASE_HPP
#define RAGGED_STORAGE_BASE_HPP

#include "RaggedTimeSeries/storage/RaggedStorageCache.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <utility>

/**
 * @brief CRTP base class for ragged storage implementations.
 *
 * Eliminates virtual function overhead on direct storage calls while maintaining
 * a uniform interface across owning, view, and lazy storage backends.
 *
 * @tparam Derived The concrete storage implementation type
 * @tparam TData The payload type stored per entry
 * @tparam WithEntityIds Whether this storage backend tracks per-entry `EntityId`s
 */
template<typename Derived, typename TData, bool WithEntityIds = true>
class RaggedStorageBase {
public:
    static constexpr bool has_entity_ids = WithEntityIds;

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

    [[nodiscard]] EntityId getEntityId(size_t idx) const
        requires(WithEntityIds)
    {
        return static_cast<Derived const *>(this)->getEntityIdImpl(idx);
    }

    // ========== EntityId Lookup ==========

    [[nodiscard]] std::optional<size_t> findByEntityId(EntityId id) const
        requires(WithEntityIds)
    {
        return static_cast<Derived const *>(this)->findByEntityIdImpl(id);
    }

    // ========== Time-based Access ==========

    [[nodiscard]] std::pair<size_t, size_t> getTimeRange(TimeFrameIndex time) const {
        return static_cast<Derived const *>(this)->getTimeRangeImpl(time);
    }

    [[nodiscard]] size_t getTimeCount() const {
        return static_cast<Derived const *>(this)->getTimeCountImpl();
    }

    [[nodiscard]] bool hasDataAtTime(TimeFrameIndex time) const {
        auto const [start, end] = getTimeRange(time);
        return start < end;
    }

    [[nodiscard]] std::span<TData const> getSpanAtTime(TimeFrameIndex time) const {
        if constexpr (requires(Derived const & d) { d.getSpanAtTimeImpl(time); }) {
            return static_cast<Derived const *>(this)->getSpanAtTimeImpl(time);
        } else {
            return {};
        }
    }

    // ========== Storage Type ==========

    [[nodiscard]] RaggedStorageType getStorageType() const {
        return static_cast<Derived const *>(this)->getStorageTypeImpl();
    }

    [[nodiscard]] bool isView() const {
        return getStorageType() == RaggedStorageType::View;
    }

    [[nodiscard]] bool isLazy() const {
        return getStorageType() == RaggedStorageType::Lazy;
    }

    // ========== Cache Optimization ==========

    [[nodiscard]] RaggedStorageCache<TData, WithEntityIds> tryGetCache() const {
        return static_cast<Derived const *>(this)->tryGetCacheImpl();
    }

protected:
    ~RaggedStorageBase() = default;

private:
    RaggedStorageBase() = default;
    friend Derived;
};

#endif// RAGGED_STORAGE_BASE_HPP

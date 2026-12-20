/**
 * @file LazyEntityIdIndex.hpp
 * @brief Three-tier value-semantic EntityId-to-storage-index accelerator for owning DataObject storage.
 * @ingroup Entity
 */
#ifndef NEURALYZER_LAZY_ENTITY_ID_INDEX_HPP
#define NEURALYZER_LAZY_ENTITY_ID_INDEX_HPP

#include "EntityId.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

/**
 * @brief Active lookup regime of a @ref LazyEntityIdIndex.
 */
enum class EntityIdIndexTier : std::uint8_t {
    UnboundOrEmpty = 0,///< Tier 0: empty storage or all elements carry sentinel `EntityId{0}`
    ContiguousBase = 1,///< Tier 1: `ids[i].id == base.id + i` for all `i` (`0` heap bytes, `O(1)` subtraction)
    LazyFlatHash = 2   ///< Tier 2: non-contiguous non-zero IDs (open-addressed flat table built on demand)
};

/**
 * @brief Three-tier `EntityId -> size_t` index shared across owning `DataObject` storage backends.
 *
 * Eliminates eager `std::unordered_map<EntityId, size_t>` node allocations and per-mutation
 * $O(N)$ tail-shift hash rewrites across `OwningDigitalEventStorage`,
 * `RelativeOwningDigitalEventStorage`, `OwningDigitalIntervalStorage`, and `OwningRaggedStorage`:
 *
 * - **Tier 0 (`UnboundOrEmpty`):** Unbound temporary and shadow-replay containers hold only
 *   `EntityId{0}`. Lookups return `std::nullopt` immediately with `0` heap bytes and `0` locks.
 * - **Tier 1 (`ContiguousBase`):** Freshly bound loads and transform outputs receive contiguous
 *   `[base_id, base_id + N)` IDs from `EntityRegistry`. Lookups resolve in one subtraction and
 *   bounds check with `0` heap bytes and `0` locks. Head/tail erasures and sequential appends
 *   preserve Tier 1 in $O(1)$.
 * - **Tier 2 (`LazyFlatHash`):** Out-of-order inserts, middle erasures, or `moveByEntityIds`
 *   mark the flat index dirty in $O(1)`. Only if `find()` is subsequently called does the index
 *   materialize a single contiguous power-of-2 open-addressed table (load factor `<= 0.5`).
 *
 * ### Thread Safety & Copy-on-Write Value Semantics
 * - Concurrent `const` readers (`find()`) on shared `Owning*Storage const` instances (CoW views
 *   and parallel shadow-DAG workers) synchronize lazy Tier-2 construction via an acquire/release
 *   ready flag + double-checked mutex; Tier 0, Tier 1, and already-built Tier 2 lookups are lock-free.
 * - Copy construction/assignment copies only immutable non-`mutable` metadata (`_contiguous_base_id`,
 *   `_has_nonzero_ids`) and resets the copy's lazy cache to unbuilt without touching `other`'s
 *   mutable cache, making concurrent `const` lookup + CoW storage cloning race-free without locks.
 *
 * @see EntityRegistry
 */
class LazyEntityIdIndex {
public:
    LazyEntityIdIndex() noexcept = default;
    ~LazyEntityIdIndex() = default;

    LazyEntityIdIndex(LazyEntityIdIndex const & other) noexcept
        : _contiguous_base_id(other._contiguous_base_id),
          _has_nonzero_ids(other._has_nonzero_ids) {}

    LazyEntityIdIndex & operator=(LazyEntityIdIndex const & other) noexcept {
        if (this != &other) {
            _contiguous_base_id = other._contiguous_base_id;
            _has_nonzero_ids = other._has_nonzero_ids;
            _flat_ready.store(false, std::memory_order_relaxed);
            _flat_buckets.clear();
        }
        return *this;
    }

    LazyEntityIdIndex(LazyEntityIdIndex && other) noexcept
        : _contiguous_base_id(other._contiguous_base_id),
          _has_nonzero_ids(other._has_nonzero_ids),
          _flat_ready(other._flat_ready.load(std::memory_order_relaxed)),
          _flat_buckets(std::move(other._flat_buckets)) {
        other.resetEmpty();
    }

    LazyEntityIdIndex & operator=(LazyEntityIdIndex && other) noexcept {
        if (this != &other) {
            _contiguous_base_id = other._contiguous_base_id;
            _has_nonzero_ids = other._has_nonzero_ids;
            _flat_ready.store(other._flat_ready.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
            _flat_buckets = std::move(other._flat_buckets);
            other.resetEmpty();
        }
        return *this;
    }

    // ========== Lookup ==========

    /**
     * @brief Resolve a non-zero @p id to its current 0-based index in @p current_ids.
     *
     * Sentinel `EntityId{0}` (`!id.isValid()`) always returns `std::nullopt`.
     *
     * @pre @p current_ids must match the storage's current `_entity_ids` span.
     * @param id EntityId to locate.
     * @param current_ids Current `_entity_ids` span of the owning storage.
     * @return Storage index in `[0, current_ids.size())`, or `std::nullopt` if absent.
     */
    [[nodiscard]] std::optional<std::size_t> find(
            EntityId id,
            std::span<EntityId const> current_ids) const {
        assert((!_contiguous_base_id.has_value() || _has_nonzero_ids) &&
               "LazyEntityIdIndex::find: contiguous base requires _has_nonzero_ids");
        if (!id.isValid() || !_has_nonzero_ids || current_ids.empty()) {
            return std::nullopt;
        }

        if (_contiguous_base_id.has_value()) {
            std::uint64_t const base = _contiguous_base_id->id;
            if (id.id >= base && (id.id - base) < current_ids.size()) {
                auto const idx = static_cast<std::size_t>(id.id - base);
                assert(current_ids[idx] == id &&
                       "LazyEntityIdIndex::find: Tier 1 contiguous invariant out of sync with current_ids");
                return idx;
            }
            return std::nullopt;
        }

        if (!_flat_ready.load(std::memory_order_acquire)) {
            _ensureFlatTableBuilt(current_ids);
        }

        if (_flat_buckets.empty()) {
            return std::nullopt;
        }

        std::size_t const mask = _flat_buckets.size() - 1U;
        std::size_t slot = static_cast<std::size_t>(_mixEntityId(id.id)) & mask;
        for (;;) {
            FlatBucket const & bucket = _flat_buckets[slot];
            if (bucket.key_id == id.id) {
                return bucket.index;
            }
            if (bucket.key_id == 0U) {
                return std::nullopt;
            }
            slot = (slot + 1U) & mask;
        }
    }

    // ========== Exclusive Non-Const Mutation Notifications ==========

    /**
     * @brief Reset to empty Tier-0 state and release any cached flat hash buckets.
     */
    void resetEmpty() noexcept {
        _contiguous_base_id.reset();
        _has_nonzero_ids = false;
        _flat_ready.store(false, std::memory_order_relaxed);
        _flat_buckets.clear();
    }

    /**
     * @brief Recompute Tier 0 / Tier 1 / dirty Tier 2 metadata from @p current_ids in one zero-allocation pass.
     *
     * Early-exits in $O(1)$ as soon as both a non-zero ID and a contiguity break are observed.
     */
    void rebuildMetadataFromSpan(std::span<EntityId const> current_ids) noexcept {
        _flat_ready.store(false, std::memory_order_relaxed);
        if (current_ids.empty()) {
            _contiguous_base_id.reset();
            _has_nonzero_ids = false;
            return;
        }

        std::uint64_t const first = current_ids[0].id;
        bool any_nonzero = (first != 0U);
        bool all_contiguous = any_nonzero &&
                              (first <= (std::numeric_limits<std::uint64_t>::max() - current_ids.size()));

        for (std::size_t i = 1; i < current_ids.size(); ++i) {
            std::uint64_t const v = current_ids[i].id;
            any_nonzero = any_nonzero || (v != 0U);
            if (all_contiguous && v != (first + i)) {
                all_contiguous = false;
            }
            if (any_nonzero && !all_contiguous) {
                break;
            }
        }

        _has_nonzero_ids = any_nonzero;
        _contiguous_base_id = (any_nonzero && all_contiguous)
                                      ? std::optional<EntityId>{EntityId{first}}
                                      : std::nullopt;
    }

    /**
     * @brief Notify that @p appended_id was appended at the back (`index == new_size - 1`).
     * @pre `new_size >= 1`
     */
    void onAppendBack(EntityId appended_id, std::size_t new_size) noexcept {
        assert(new_size >= 1U && "LazyEntityIdIndex::onAppendBack: new_size must be >= 1");
        if (!appended_id.isValid()) {
            if (_has_nonzero_ids) {
                _contiguous_base_id.reset();
            }
            return;
        }

        if (new_size == 1U) {
            _has_nonzero_ids = true;
            _contiguous_base_id = appended_id;
            _flat_ready.store(false, std::memory_order_relaxed);
            return;
        }

        if (_contiguous_base_id.has_value()) {
            std::uint64_t const base = _contiguous_base_id->id;
            if (appended_id.id > base && (appended_id.id - base) == (new_size - 1U)) {
                return;// Remains Tier 1 contiguous in O(1)
            }
            _contiguous_base_id.reset();
            _flat_ready.store(false, std::memory_order_relaxed);
            return;
        }

        _has_nonzero_ids = true;
        _flat_ready.store(false, std::memory_order_relaxed);
    }

    /**
     * @brief Notify that @p inserted_id was inserted at @p insert_idx (`new_size` total elements).
     * @pre `new_size >= 1 && insert_idx < new_size`
     */
    void onInsertAt(std::size_t insert_idx, EntityId inserted_id, std::size_t new_size) noexcept {
        assert(new_size >= 1U && insert_idx < new_size &&
               "LazyEntityIdIndex::onInsertAt: insert_idx out of bounds");
        if ((insert_idx + 1U) == new_size) {
            onAppendBack(inserted_id, new_size);
            return;
        }

        if (!_has_nonzero_ids && !inserted_id.isValid()) {
            return;
        }

        if (insert_idx == 0U && _contiguous_base_id.has_value() &&
            _contiguous_base_id->id > 1U && inserted_id.isValid() &&
            (_contiguous_base_id->id - 1U) == inserted_id.id) {
            _contiguous_base_id = inserted_id;
            return;
        }

        _has_nonzero_ids = _has_nonzero_ids || inserted_id.isValid();
        _contiguous_base_id.reset();
        _flat_ready.store(false, std::memory_order_relaxed);
    }

    /**
     * @brief Notify that a contiguous slice `[start, start + count)` was erased (`remaining_ids.size() == new_size`).
     * @pre `start <= remaining_ids.size()`
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    void onEraseRange(
            std::size_t start,
            std::size_t count,
            std::span<EntityId const> remaining_ids) noexcept {
        std::size_t const new_size = remaining_ids.size();
        assert(start <= new_size && "LazyEntityIdIndex::onEraseRange: start out of bounds");

        if (count == 0U) {
            return;
        }
        if (new_size == 0U) {
            resetEmpty();
            return;
        }
        if (!_has_nonzero_ids) {
            return;
        }

        if (_contiguous_base_id.has_value()) {
            if (start == new_size) {
                return;// Erased tail slice: [base, base + new_size) stays contiguous
            }
            if (start == 0U) {
                _contiguous_base_id = EntityId{_contiguous_base_id->id + count};
                return;// Erased head slice: [base + count, base + count + new_size) stays contiguous
            }
            _contiguous_base_id.reset();
            _flat_ready.store(false, std::memory_order_relaxed);
            return;
        }

        if (new_size == 1U) {
            rebuildMetadataFromSpan(remaining_ids);
            return;
        }

        _flat_ready.store(false, std::memory_order_relaxed);
    }

    /**
     * @brief Notify that the element formerly at @p erased_idx was erased (`remaining_ids.size() == new_size`).
     * @pre `erased_idx <= remaining_ids.size()`
     */
    void onEraseAt(std::size_t erased_idx, std::span<EntityId const> remaining_ids) noexcept {
        onEraseRange(erased_idx, 1U, remaining_ids);
    }

    /**
     * @brief Notify that `current_ids[idx]` was overwritten from @p old_id to @p new_id in place.
     * @pre `idx < current_ids.size()`
     */
    void onOverwriteAt(
            std::size_t idx,
            EntityId old_id,
            EntityId new_id,
            std::span<EntityId const> current_ids) noexcept {
        assert(idx < current_ids.size() && "LazyEntityIdIndex::onOverwriteAt: idx out of bounds");
        if (old_id == new_id) {
            return;
        }
        if (!_has_nonzero_ids && !new_id.isValid()) {
            return;
        }
        if (_contiguous_base_id.has_value() && new_id.isValid() &&
            new_id.id == (_contiguous_base_id->id + idx)) {
            return;
        }
        if (current_ids.size() == 1U) {
            rebuildMetadataFromSpan(current_ids);
            return;
        }

        _has_nonzero_ids = _has_nonzero_ids || new_id.isValid();
        _contiguous_base_id.reset();
        _flat_ready.store(false, std::memory_order_relaxed);
    }

    // ========== Introspection (Testing & Diagnostics) ==========

    [[nodiscard]] EntityIdIndexTier tier() const noexcept {
        if (!_has_nonzero_ids) {
            return EntityIdIndexTier::UnboundOrEmpty;
        }
        if (_contiguous_base_id.has_value()) {
            return EntityIdIndexTier::ContiguousBase;
        }
        return EntityIdIndexTier::LazyFlatHash;
    }

    [[nodiscard]] std::optional<EntityId> contiguousBaseId() const noexcept {
        return _contiguous_base_id;
    }

    [[nodiscard]] bool isFlatTableReady() const noexcept {
        return _flat_ready.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::size_t flatBucketCapacity() const noexcept {
        return _flat_buckets.size();
    }

private:
    struct FlatBucket {
        std::uint64_t key_id{0};///< `0` = empty sentinel (`EntityId{0}` is never indexed)
        std::size_t index{0};
    };

    [[nodiscard]] static constexpr std::uint64_t _mixEntityId(std::uint64_t x) noexcept {
        x ^= x >> 30U;
        x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27U;
        x *= 0x94d049bb133111ebULL;
        x ^= x >> 31U;
        return x;
    }

    void _ensureFlatTableBuilt(std::span<EntityId const> current_ids) const {
        std::scoped_lock const lock(_build_mutex);
        if (_flat_ready.load(std::memory_order_relaxed)) {
            return;
        }

        std::size_t nonzero_count = 0;
        for (EntityId const eid: current_ids) {
            if (eid.isValid()) {
                ++nonzero_count;
            }
        }

        _flat_buckets.clear();
        if (nonzero_count > 0U) {
            std::size_t const capacity =
                    std::bit_ceil(std::max<std::size_t>(8U, nonzero_count * 2U));
            _flat_buckets.assign(capacity, FlatBucket{});
            std::size_t const mask = capacity - 1U;

            for (std::size_t i = 0; i < current_ids.size(); ++i) {
                std::uint64_t const key = current_ids[i].id;
                if (key == 0U) {
                    continue;
                }
                std::size_t slot = static_cast<std::size_t>(_mixEntityId(key)) & mask;
                for (;;) {
                    FlatBucket & bucket = _flat_buckets[slot];
                    if (bucket.key_id == 0U || bucket.key_id == key) {
                        bucket.key_id = key;
                        bucket.index = i;
                        break;
                    }
                    slot = (slot + 1U) & mask;
                }
            }
        }

        _flat_ready.store(true, std::memory_order_release);
    }

    std::optional<EntityId> _contiguous_base_id{};
    bool _has_nonzero_ids{false};
    mutable std::atomic<bool> _flat_ready{false};
    mutable std::mutex _build_mutex{};
    mutable std::vector<FlatBucket> _flat_buckets{};
};

#endif// NEURALYZER_LAZY_ENTITY_ID_INDEX_HPP

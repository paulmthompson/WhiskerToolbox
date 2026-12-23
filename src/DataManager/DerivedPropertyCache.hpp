/**
 * @file DerivedPropertyCache.hpp
 * @brief Decentralized compile-time tag cache for derived container properties with fidelity promotion
 *
 * Stores lazily computed derived properties (such as summary moments or contiguous temporal
 * segment partitions) externally to containers, keyed by `(data_id, clock_id, Tag::Params)` inside
 * type-erased per-tag buckets. Container and clock revision counters (`edit_version`) and achieved
 * `PropertyFidelity` are stored in the slot entry rather than the map key so in-place mutations and
 * `Approximate -> Exact` promotions overwrite the existing slot with zero obsolete-key buildup,
 * while bounded per-bucket LRU eviction prevents parameter sweeps from growing memory unboundedly.
 *
 * @note Owns ephemeral derived-property memoization and thread-safe read/write coordination;
 *       containers remain zero-overhead and cache-unaware, and property tag definitions live
 *       alongside their domain algorithms rather than in this header.
 */
#ifndef DATAMANAGER_DERIVED_PROPERTY_CACHE_HPP
#define DATAMANAGER_DERIVED_PROPERTY_CACHE_HPP

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace Neuralyzer {

/**
 * @brief Minimum computation fidelity requested from or achieved by a cached derived property.
 *
 * Ordered monotonically (`Approximate < Exact`): an `Exact` entry satisfies both `Exact` and
 * `Approximate` queries, whereas an `Exact` query upgrades an existing `Approximate` entry in-place.
 */
enum class PropertyFidelity : std::uint8_t {
    Approximate = 0,///< Deterministic fast estimate allowed when a tag offers an approximate path
    Exact = 1       ///< Full exact computation required
};

namespace detail {

template<typename Tag, typename = void>
struct ParamsHashSelector {
    struct Hash {
        [[nodiscard]] std::size_t operator()(typename Tag::Params const & p) const noexcept {
            if constexpr (std::is_empty_v<typename Tag::Params>) {
                static_cast<void>(p);
                return 0U;
            } else {
                return std::hash<typename Tag::Params>{}(p);
            }
        }
    };
    using type = Hash;
};

template<typename Tag>
struct ParamsHashSelector<Tag, std::void_t<typename Tag::ParamsHash>> {
    using type = typename Tag::ParamsHash;
};

template<typename Tag, typename DataT>
[[nodiscard]] std::pair<typename Tag::Result, PropertyFidelity> invokeTagCompute(
        DataT const & data,
        TimeFrame const * clock,
        typename Tag::Params const & params,
        PropertyFidelity min_fidelity) {
    if constexpr (Tag::depends_on_clock) {
        if (min_fidelity == PropertyFidelity::Approximate) {
            if constexpr (requires {
                              { Tag::computeApproximate(data, clock, params) }
                              -> std::same_as<std::pair<typename Tag::Result, bool>>;
                          }) {
                auto [result, is_exact] = Tag::computeApproximate(data, clock, params);
                return {std::move(result),
                        is_exact ? PropertyFidelity::Exact : PropertyFidelity::Approximate};
            }
        }
        return {Tag::compute(data, clock, params), PropertyFidelity::Exact};
    } else {
        static_cast<void>(clock);
        if (min_fidelity == PropertyFidelity::Approximate) {
            if constexpr (requires {
                              { Tag::computeApproximate(data, params) }
                              -> std::same_as<std::pair<typename Tag::Result, bool>>;
                          }) {
                auto [result, is_exact] = Tag::computeApproximate(data, params);
                return {std::move(result),
                        is_exact ? PropertyFidelity::Exact : PropertyFidelity::Approximate};
            }
        }
        return {Tag::compute(data, params), PropertyFidelity::Exact};
    }
}

[[nodiscard]] inline std::size_t combineHash(std::size_t seed, std::size_t value) noexcept {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
}

}// namespace detail

/**
 * @brief Thread-safe decentralized derived-property cache keyed by compile-time `Tag` types.
 *
 * A `Tag` defines:
 * - `Params` (equality-comparable; empty structs need no hash, non-empty structs provide either
 *   `Tag::ParamsHash` or `std::hash<Tag::Params>`)
 * - `Result` (returned as `std::shared_ptr<Result const>`)
 * - `static constexpr bool depends_on_clock`
 * - `static Result compute(DataT const &, Params const &)` when `!depends_on_clock`, or
 *   `static Result compute(DataT const &, TimeFrame const *, Params const &)` when `depends_on_clock`
 * - Optional `static std::pair<Result, bool> computeApproximate(...)` (second element `is_exact`)
 *   with the same signature for deterministic fast estimates under `PropertyFidelity::Approximate`.
 */
class DerivedPropertyCache {
public:
    static constexpr std::size_t kDefaultMaxEntriesPerBucket = 256U;

    explicit DerivedPropertyCache(
            std::size_t max_entries_per_bucket = kDefaultMaxEntriesPerBucket) noexcept;
    ~DerivedPropertyCache();

    DerivedPropertyCache(DerivedPropertyCache const &) = delete;
    DerivedPropertyCache & operator=(DerivedPropertyCache const &) = delete;
    DerivedPropertyCache(DerivedPropertyCache &&) = delete;
    DerivedPropertyCache & operator=(DerivedPropertyCache &&) = delete;

    /**
     * @brief Query or compute `Tag::Result` for `(data, clock, params)` at `>= min_fidelity`.
     *
     * Bypasses the cache without acquiring internal locks whenever `data.containerId()` is invalid
     * (`EntityId{0}`), `Tag::depends_on_clock && clock != nullptr && !clock->containerId().isValid()`,
     * or `maxEntriesPerBucket() == 0`. All tag computations execute strictly outside the cache lock.
     */
    template<typename Tag, typename DataT>
    [[nodiscard]] std::shared_ptr<typename Tag::Result const> query(
            DataT const & data,
            TimeFrame const * clock = nullptr,
            typename Tag::Params const & params = {},
            PropertyFidelity min_fidelity = PropertyFidelity::Exact) {
        using ResultT = typename Tag::Result;

        EntityId const data_id = data.containerId();
        bool const clock_unbound =
                Tag::depends_on_clock && clock != nullptr && !clock->containerId().isValid();
        if (_max_entries_per_bucket == 0U || !data_id.isValid() || clock_unbound) {
            auto [res, _] = detail::invokeTagCompute<Tag>(data, clock, params, min_fidelity);
            return std::make_shared<ResultT const>(std::move(res));
        }

        EntityId const clock_id =
                (Tag::depends_on_clock && clock != nullptr) ? clock->containerId() : EntityId{0};
        std::uint32_t const data_ver = data.version();
        std::uint32_t const clock_ver =
                (Tag::depends_on_clock && clock != nullptr) ? clock->version() : 0U;

        using BucketT = TypedBucket<Tag>;
        typename BucketT::Key const key{
                .data_id = data_id,
                .clock_id = clock_id,
                .params = params};
        void const * const tag_key = tagId<Tag>();

        // Fast path: concurrent read under shared_lock
        {
            std::shared_lock const read_lock(_mutex);
            if (auto const bucket_it = _buckets.find(tag_key); bucket_it != _buckets.end()) {
                auto const * bucket = static_cast<BucketT const *>(bucket_it->second.get());
                if (auto const entry_it = bucket->entries.find(key);
                    entry_it != bucket->entries.end()) {
                    auto const & entry = entry_it->second;
                    if (entry.data_version == data_ver &&
                        entry.clock_version == clock_ver &&
                        entry.achieved_fidelity >= min_fidelity &&
                        entry.value != nullptr) {
                        entry.last_access_seq.store(
                                _access_clock.fetch_add(1U, std::memory_order_relaxed) + 1U,
                                std::memory_order_relaxed);
                        return entry.value;
                    }
                }
            }
        }

        // Slow path: compute strictly outside the lock
        auto [computed, achieved] =
                detail::invokeTagCompute<Tag>(data, clock, params, min_fidelity);
        auto value_ptr = std::make_shared<ResultT const>(std::move(computed));

        // Commit under unique_lock with race-safe monotonic version & fidelity checks
        {
            std::unique_lock const write_lock(_mutex);
            auto & bucket_ptr = _buckets[tag_key];
            if (!bucket_ptr) {
                bucket_ptr = std::make_unique<BucketT>();
            }
            auto * bucket = static_cast<BucketT *>(bucket_ptr.get());

            auto const existing_it = bucket->entries.find(key);
            if (existing_it != bucket->entries.end()) {
                auto & existing = existing_it->second;
                bool const existing_newer =
                        existing.data_version > data_ver ||
                        (existing.data_version == data_ver && existing.clock_version > clock_ver);
                if (existing_newer) {
                    // Preserve fresher entry installed by a concurrent writer; return our snapshot.
                    return value_ptr;
                }
                if (existing.data_version == data_ver &&
                    existing.clock_version == clock_ver &&
                    existing.achieved_fidelity >= achieved &&
                    existing.value != nullptr) {
                    existing.last_access_seq.store(
                            _access_clock.fetch_add(1U, std::memory_order_relaxed) + 1U,
                            std::memory_order_relaxed);
                    return existing.value;
                }
                existing.data_version = data_ver;
                existing.clock_version = clock_ver;
                existing.achieved_fidelity = achieved;
                existing.value = value_ptr;
                existing.last_access_seq.store(
                        _access_clock.fetch_add(1U, std::memory_order_relaxed) + 1U,
                        std::memory_order_relaxed);
                return value_ptr;
            }

            if (bucket->entries.size() >= _max_entries_per_bucket) {
                bucket->evictLeastRecentlyUsed();
            }

            auto [inserted_it, _] = bucket->entries.try_emplace(key);
            auto & entry = inserted_it->second;
            entry.data_version = data_ver;
            entry.clock_version = clock_ver;
            entry.achieved_fidelity = achieved;
            entry.value = value_ptr;
            entry.last_access_seq.store(
                    _access_clock.fetch_add(1U, std::memory_order_relaxed) + 1U,
                    std::memory_order_relaxed);
        }

        return value_ptr;
    }

    /**
     * @brief Eagerly evict all cached entries across all buckets referencing @p container_id
     *        as either the data container or the clock.
     */
    void evictContainer(EntityId container_id);

    /**
     * @brief Drop all cached entries across all tag buckets.
     */
    void clear();

    /**
     * @brief Return the total number of cached entries currently resident across all tag buckets.
     */
    [[nodiscard]] std::size_t entryCount() const;

    /**
     * @brief Return the configured per-tag-bucket entry capacity (`0` disables caching).
     */
    [[nodiscard]] std::size_t maxEntriesPerBucket() const noexcept {
        return _max_entries_per_bucket;
    }

private:
    struct IBucket {
        virtual ~IBucket() = default;
        virtual void evictContainer(EntityId id) = 0;
        virtual void clear() = 0;
        [[nodiscard]] virtual std::size_t size() const noexcept = 0;
    };

    template<typename Tag>
    struct TypedBucket final : IBucket {
        struct Key {
            EntityId data_id{0};
            EntityId clock_id{0};
            typename Tag::Params params{};

            [[nodiscard]] bool operator==(Key const &) const = default;
        };

        struct KeyHash {
            [[nodiscard]] std::size_t operator()(Key const & k) const noexcept {
                std::size_t seed = std::hash<EntityId>{}(k.data_id);
                seed = detail::combineHash(seed, std::hash<EntityId>{}(k.clock_id));
                typename detail::ParamsHashSelector<Tag>::type params_hash{};
                return detail::combineHash(seed, params_hash(k.params));
            }
        };

        struct Entry {
            std::uint32_t data_version{0U};
            std::uint32_t clock_version{0U};
            PropertyFidelity achieved_fidelity{PropertyFidelity::Exact};
            mutable std::atomic<std::uint64_t> last_access_seq{0U};
            std::shared_ptr<typename Tag::Result const> value;

            Entry() noexcept = default;
            Entry(Entry const &) = delete;
            Entry & operator=(Entry const &) = delete;
            Entry(Entry &&) = delete;
            Entry & operator=(Entry &&) = delete;
        };

        std::unordered_map<Key, Entry, KeyHash> entries;

        void evictContainer(EntityId id) override {
            if (!id.isValid()) {
                return;
            }
            for (auto it = entries.begin(); it != entries.end();) {
                if (it->first.data_id == id || it->first.clock_id == id) {
                    it = entries.erase(it);
                } else {
                    ++it;
                }
            }
        }

        void clear() override { entries.clear(); }

        [[nodiscard]] std::size_t size() const noexcept override { return entries.size(); }

        void evictLeastRecentlyUsed() {
            if (entries.empty()) {
                return;
            }
            auto victim = entries.begin();
            std::uint64_t min_seq = victim->second.last_access_seq.load(std::memory_order_relaxed);
            for (auto it = std::next(victim); it != entries.end(); ++it) {
                std::uint64_t const seq = it->second.last_access_seq.load(std::memory_order_relaxed);
                if (seq < min_seq) {
                    min_seq = seq;
                    victim = it;
                }
            }
            entries.erase(victim);
        }
    };

    template<typename Tag>
    [[nodiscard]] static void const * tagId() noexcept {
        static char const anchor = 0;
        return &anchor;
    }

    std::size_t _max_entries_per_bucket{kDefaultMaxEntriesPerBucket};
    mutable std::atomic<std::uint64_t> _access_clock{0U};
    mutable std::shared_mutex _mutex;
    std::unordered_map<void const *, std::unique_ptr<IBucket>> _buckets;
};

/**
 * @brief Cache-oblivious entry point for querying derived properties.
 *
 * Uses @p cache_or_null when non-null and @p data (plus @p clock when `Tag::depends_on_clock`)
 * carries a valid `EntityId`; otherwise computes `Tag` directly with zero cache overhead.
 */
template<typename Tag, typename DataT>
[[nodiscard]] std::shared_ptr<typename Tag::Result const> queryProperty(
        DerivedPropertyCache * cache_or_null,
        DataT const & data,
        TimeFrame const * clock = nullptr,
        typename Tag::Params const & params = {},
        PropertyFidelity min_fidelity = PropertyFidelity::Exact) {
    if (cache_or_null != nullptr) {
        return cache_or_null->query<Tag>(data, clock, params, min_fidelity);
    }
    auto [res, _] = detail::invokeTagCompute<Tag>(data, clock, params, min_fidelity);
    return std::make_shared<typename Tag::Result const>(std::move(res));
}

}// namespace Neuralyzer

#endif// DATAMANAGER_DERIVED_PROPERTY_CACHE_HPP

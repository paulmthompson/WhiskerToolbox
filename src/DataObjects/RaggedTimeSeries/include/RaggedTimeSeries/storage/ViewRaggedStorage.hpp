/**
 * @file ViewRaggedStorage.hpp
 * @brief Zero-copy contiguous slice and sparse-index view storage backend for RaggedTimeSeries.
 *
 * References an immutable shared `OwningRaggedStorage<TData, WithEntityIds> const` in either
 * zero-allocation contiguous-slice mode (`[range_start, range_end)`) or sparse-index mode
 * (`_indices`). When `WithEntityIds == false`, local entity-lookup accelerators compile out
 * via Empty Base Optimization while preserving $O(\log T)$ time-range slicing and contiguous
 * `getSpanAtTime()` access.
 *
 * @note Owns read-only slice/subset indexing over an owning buffer; Copy-on-Write detach
 *       semantics and container metadata belong to outer wrapper/container layers.
 */

#ifndef VIEW_RAGGED_STORAGE_HPP
#define VIEW_RAGGED_STORAGE_HPP

#include "RaggedTimeSeries/storage/OwningRaggedStorage.hpp"
#include "RaggedTimeSeries/storage/RaggedStorageBase.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace detail {

template<bool WithEntityIds>
struct ViewRaggedEntityAccelerators;

template<>
struct ViewRaggedEntityAccelerators<true> {
    std::vector<EntityId> _local_entity_ids;
    LazyEntityIdIndex _local_entity_index;
};

template<>
struct ViewRaggedEntityAccelerators<false> {};

}// namespace detail

/**
 * @brief View-based ragged storage referencing an immutable shared `OwningRaggedStorage`.
 *
 * Supports two modes:
 * - **Contiguous slice mode (`_is_contiguous_range == true`):** Zero-allocation `(elem_start, elem_end)`
 *   slice with optional `[tr_start, tr_end)` subspan into `_source->timeRanges()`.
 * - **Sparse subset mode (`_is_contiguous_range == false`):** Sorted `_indices` into `_source` backed
 *   by flat sorted `_local_time_ranges` (and `LazyEntityIdIndex` when `WithEntityIds == true`).
 *
 * @tparam TData The payload type stored per entry
 * @tparam WithEntityIds Whether per-entry `EntityId` indexing is enabled
 */
template<typename TData, bool WithEntityIds = true>
class ViewRaggedStorage
    : public RaggedStorageBase<ViewRaggedStorage<TData, WithEntityIds>, TData, WithEntityIds>,
      private detail::ViewRaggedEntityAccelerators<WithEntityIds> {
public:
    /**
     * @brief Construct an empty view referencing @p source storage (`0` heap allocations).
     */
    explicit ViewRaggedStorage(std::shared_ptr<OwningRaggedStorage<TData, WithEntityIds> const> source)
        : _source(std::move(source)) {}

    ~ViewRaggedStorage() = default;

    ViewRaggedStorage(ViewRaggedStorage const & other)
        : detail::ViewRaggedEntityAccelerators<WithEntityIds>(other),
          _source(other._source),
          _indices(other._is_contiguous_range ? std::vector<size_t>{} : other._indices),
          _indices_materialized(!other._is_contiguous_range),
          _local_time_ranges(other._local_time_ranges),
          _is_contiguous_range(other._is_contiguous_range),
          _has_contiguous_time_subspan(other._has_contiguous_time_subspan),
          _range_start(other._range_start),
          _range_end(other._range_end),
          _tr_start(other._tr_start),
          _tr_end(other._tr_end) {}

    ViewRaggedStorage & operator=(ViewRaggedStorage const & other) {
        if (this != &other) {
            static_cast<detail::ViewRaggedEntityAccelerators<WithEntityIds> &>(*this) = other;
            _source = other._source;
            if (other._is_contiguous_range) {
                _indices.clear();
                _indices_materialized.store(false, std::memory_order_relaxed);
            } else {
                _indices = other._indices;
                _indices_materialized.store(true, std::memory_order_relaxed);
            }
            _local_time_ranges = other._local_time_ranges;
            _rebased_time_ranges.clear();
            _rebased_time_ranges_ready.store(false, std::memory_order_relaxed);
            _is_contiguous_range = other._is_contiguous_range;
            _has_contiguous_time_subspan = other._has_contiguous_time_subspan;
            _range_start = other._range_start;
            _range_end = other._range_end;
            _tr_start = other._tr_start;
            _tr_end = other._tr_end;
        }
        return *this;
    }

    ViewRaggedStorage(ViewRaggedStorage && other) noexcept
        : detail::ViewRaggedEntityAccelerators<WithEntityIds>(std::move(other)),
          _source(std::move(other._source)),
          _indices(std::move(other._indices)),
          _indices_materialized(other._indices_materialized.load(std::memory_order_relaxed)),
          _local_time_ranges(std::move(other._local_time_ranges)),
          _rebased_time_ranges(std::move(other._rebased_time_ranges)),
          _rebased_time_ranges_ready(other._rebased_time_ranges_ready.load(std::memory_order_relaxed)),
          _is_contiguous_range(other._is_contiguous_range),
          _has_contiguous_time_subspan(other._has_contiguous_time_subspan),
          _range_start(other._range_start),
          _range_end(other._range_end),
          _tr_start(other._tr_start),
          _tr_end(other._tr_end) {
        other.setContiguousTimeSlice(0U, 0U, 0U, 0U);
    }

    ViewRaggedStorage & operator=(ViewRaggedStorage && other) noexcept {
        if (this != &other) {
            static_cast<detail::ViewRaggedEntityAccelerators<WithEntityIds> &>(*this) =
                    std::move(other);
            _source = std::move(other._source);
            _indices = std::move(other._indices);
            _indices_materialized.store(
                    other._indices_materialized.load(std::memory_order_relaxed),
                    std::memory_order_relaxed);
            _local_time_ranges = std::move(other._local_time_ranges);
            _rebased_time_ranges = std::move(other._rebased_time_ranges);
            _rebased_time_ranges_ready.store(
                    other._rebased_time_ranges_ready.load(std::memory_order_relaxed),
                    std::memory_order_relaxed);
            _is_contiguous_range = other._is_contiguous_range;
            _has_contiguous_time_subspan = other._has_contiguous_time_subspan;
            _range_start = other._range_start;
            _range_end = other._range_end;
            _tr_start = other._tr_start;
            _tr_end = other._tr_end;
            other.setContiguousTimeSlice(0U, 0U, 0U, 0U);
        }
        return *this;
    }

    /**
     * @brief Set a zero-allocation contiguous `[elem_start, elem_end)` slice aligned with `[tr_start, tr_end)` in `_source->timeRanges()`.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    void setContiguousTimeSlice(size_t elem_start, size_t elem_end, size_t tr_start, size_t tr_end) noexcept {
        assert(elem_start <= elem_end && (!_source || elem_end <= _source->size()));
        assert(tr_start <= tr_end && (!_source || tr_end <= _source->getTimeCount()));
        _is_contiguous_range = true;
        _has_contiguous_time_subspan = true;
        _range_start = elem_start;
        _range_end = elem_end;
        _tr_start = tr_start;
        _tr_end = tr_end;
        _indices.clear();
        _indices_materialized.store(false, std::memory_order_relaxed);
        if constexpr (WithEntityIds) {
            this->_local_entity_ids.clear();
            this->_local_entity_index.resetEmpty();
        }
        _local_time_ranges.clear();
        _rebased_time_ranges.clear();
        _rebased_time_ranges_ready.store(false, std::memory_order_relaxed);
    }

    /**
     * @brief Set a half-open contiguous element range `[start_index, end_index)` into `_source`.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    void setContiguousRange(size_t start_index, size_t end_index) {
        assert(start_index <= end_index && (!_source || end_index <= _source->size()));
        if (!_source || start_index >= end_index) {
            setContiguousTimeSlice(0U, 0U, 0U, 0U);
            return;
        }
        if (start_index == 0U && end_index == _source->size()) {
            setAllIndices();
            return;
        }
        _is_contiguous_range = true;
        _has_contiguous_time_subspan = false;
        _range_start = start_index;
        _range_end = end_index;
        _tr_start = 0U;
        _tr_end = 0U;
        _indices.clear();
        _indices_materialized.store(false, std::memory_order_relaxed);
        if constexpr (WithEntityIds) {
            this->_local_entity_ids.clear();
            this->_local_entity_index.resetEmpty();
        }
        _rebased_time_ranges.clear();
        _rebased_time_ranges_ready.store(false, std::memory_order_relaxed);
        _rebuildContiguousRangeTimeRanges();
    }

    /**
     * @brief Set the indices this view includes (sparse mode).
     */
    void setIndices(std::vector<size_t> indices) {
        _is_contiguous_range = false;
        _has_contiguous_time_subspan = false;
        _range_start = 0U;
        _range_end = 0U;
        _tr_start = 0U;
        _tr_end = 0U;
        _indices = std::move(indices);
        _indices_materialized.store(true, std::memory_order_relaxed);
        _rebased_time_ranges.clear();
        _rebased_time_ranges_ready.store(false, std::memory_order_relaxed);
        _rebuildSparseAccelerators();
    }

    /**
     * @brief Create an O(1) zero-allocation view of all entries in `_source`.
     */
    void setAllIndices() noexcept {
        if (!_source) {
            setContiguousTimeSlice(0U, 0U, 0U, 0U);
            return;
        }
        setContiguousTimeSlice(0U, _source->size(), 0U, _source->getTimeCount());
    }

    /**
     * @brief Filter by EntityId set (`O(K log K)` using `_source->findByEntityId`).
     */
    template<typename EntityIdContainer>
    void filterByEntityIds(EntityIdContainer const & entity_ids)
        requires(WithEntityIds)
    {
        if (!_source || entity_ids.empty()) {
            setContiguousTimeSlice(0U, 0U, 0U, 0U);
            return;
        }
        std::vector<size_t> matched;
        matched.reserve(entity_ids.size());
        for (EntityId const & eid: entity_ids) {
            if (auto const idx = _source->findByEntityId(eid)) {
                matched.push_back(*idx);
            }
        }
        std::ranges::sort(matched);
        auto const u = std::ranges::unique(matched).begin();
        matched.erase(u, matched.end());
        setIndices(std::move(matched));
    }

    /**
     * @brief Filter by time range `[start, end]` inclusive (`O(log T)` time, `0` allocations when contiguous).
     */
    void filterByTimeRange(TimeFrameIndex start, TimeFrameIndex end) {
        filterSubspanByTimeRange(0U, _source ? _source->getTimeCount() : 0U, start, end);
    }

    /**
     * @brief Intersect `[parent_tr_start, parent_tr_end)` in `_source->timeRanges()` with `[start, end]` (`O(log T)`).
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    void filterSubspanByTimeRange(
            size_t parent_tr_start,
            size_t parent_tr_end,
            TimeFrameIndex start,
            TimeFrameIndex end) {
        if (!_source || start > end || _source->empty() || parent_tr_start >= parent_tr_end) {
            setContiguousTimeSlice(0U, 0U, 0U, 0U);
            return;
        }

        auto const full_tr = _source->timeRanges();
        assert(parent_tr_end <= full_tr.size());
        auto const sub_tr = full_tr.subspan(parent_tr_start, parent_tr_end - parent_tr_start);
        auto const it_lo = std::lower_bound(
                sub_tr.begin(),
                sub_tr.end(),
                start,
                [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
        auto const it_hi = std::upper_bound(
                it_lo,
                sub_tr.end(),
                end,
                [](TimeFrameIndex t, RaggedTimeRangeEntry const & entry) { return t < entry.first; });

        if (it_lo == it_hi) {
            setContiguousTimeSlice(0U, 0U, 0U, 0U);
            return;
        }

        bool contiguous = _source->areTimeBlocksChronological();
        if (!contiguous) {
            contiguous = true;
            for (auto cur = it_lo; cur + 1 != it_hi; ++cur) {
                if (cur->second.second != (cur + 1)->second.first) {
                    contiguous = false;
                    break;
                }
            }
        }

        if (contiguous) {
            auto const tr_lo = parent_tr_start + static_cast<size_t>(it_lo - sub_tr.begin());
            auto const tr_hi = parent_tr_start + static_cast<size_t>(it_hi - sub_tr.begin());
            setContiguousTimeSlice(it_lo->second.first, (it_hi - 1)->second.second, tr_lo, tr_hi);
            return;
        }

        // Discontiguous out-of-order blocks in `_source`: collect matching indices
        std::vector<size_t> matched;
        for (auto cur = it_lo; cur != it_hi; ++cur) {
            for (size_t i = cur->second.first; i < cur->second.second; ++i) {
                matched.push_back(i);
            }
        }
        setIndices(std::move(matched));
    }

    [[nodiscard]] std::shared_ptr<OwningRaggedStorage<TData, WithEntityIds> const> source() const {
        return _source;
    }

    [[nodiscard]] bool isContiguousRange() const noexcept { return _is_contiguous_range; }
    [[nodiscard]] bool hasContiguousTimeSubspan() const noexcept { return _has_contiguous_time_subspan; }
    [[nodiscard]] size_t rangeStart() const noexcept { return _range_start; }
    [[nodiscard]] size_t rangeEnd() const noexcept { return _range_end; }
    [[nodiscard]] size_t timeRangeSubspanStart() const noexcept { return _tr_start; }
    [[nodiscard]] size_t timeRangeSubspanEnd() const noexcept { return _tr_end; }

    [[nodiscard]] size_t sourceIndex(size_t local_idx) const noexcept {
        return _is_contiguous_range ? (_range_start + local_idx) : _indices[local_idx];
    }

    /**
     * @brief Get the indices vector (lazily materialized in thread-safe fashion when in contiguous mode).
     */
    [[nodiscard]] std::vector<size_t> const & indices() const {
        if (_is_contiguous_range && !_indices_materialized.load(std::memory_order_acquire)) {
            std::scoped_lock const lock(_lazy_cache_mutex);
            if (!_indices_materialized.load(std::memory_order_relaxed)) {
                _indices.resize(_range_end - _range_start);
                std::ranges::iota(_indices, _range_start);
                _indices_materialized.store(true, std::memory_order_release);
            }
        }
        return _indices;
    }

    /**
     * @brief Get the sorted flat time ranges span (`0`-based local `[start, end)` indices into this view).
     */
    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        if (_is_contiguous_range && _has_contiguous_time_subspan) {
            if (!_source || _tr_start >= _tr_end) {
                return {};
            }
            auto const sub = _source->timeRanges().subspan(_tr_start, _tr_end - _tr_start);
            if (_range_start == 0U) {
                return sub;
            }
            if (!_rebased_time_ranges_ready.load(std::memory_order_acquire)) {
                std::scoped_lock const lock(_lazy_cache_mutex);
                if (!_rebased_time_ranges_ready.load(std::memory_order_relaxed)) {
                    _rebased_time_ranges.clear();
                    _rebased_time_ranges.reserve(sub.size());
                    for (auto const & [t, r]: sub) {
                        _rebased_time_ranges.emplace_back(
                                t,
                                std::pair<size_t, size_t>{r.first - _range_start, r.second - _range_start});
                    }
                    _rebased_time_ranges_ready.store(true, std::memory_order_release);
                }
            }
            return _rebased_time_ranges;
        }
        return _local_time_ranges;
    }

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const noexcept {
        return _is_contiguous_range ? (_range_end - _range_start) : _indices.size();
    }

    [[nodiscard]] TimeFrameIndex getTimeImpl(size_t idx) const {
        return _source->getTime(sourceIndex(idx));
    }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const {
        return _source->getData(sourceIndex(idx));
    }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const
        requires(WithEntityIds)
    {
        return _source->getEntityId(sourceIndex(idx));
    }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const
        requires(WithEntityIds)
    {
        if (!id.isValid() || !_source) {
            return std::nullopt;
        }
        if (_is_contiguous_range) {
            auto const src_idx = _source->findByEntityId(id);
            if (src_idx.has_value() && *src_idx >= _range_start && *src_idx < _range_end) {
                return *src_idx - _range_start;
            }
            return std::nullopt;
        }
        return this->_local_entity_index.find(id, this->_local_entity_ids);
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        if (_is_contiguous_range && _has_contiguous_time_subspan) {
            if (!_source || _tr_start >= _tr_end) {
                return {0, 0};
            }
            auto const sub = _source->timeRanges().subspan(_tr_start, _tr_end - _tr_start);
            auto const it = std::lower_bound(
                    sub.begin(),
                    sub.end(),
                    time,
                    [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
            if (it == sub.end() || it->first != time) {
                return {0, 0};
            }
            return {it->second.first - _range_start, it->second.second - _range_start};
        }

        auto const it = std::lower_bound(
                _local_time_ranges.begin(),
                _local_time_ranges.end(),
                time,
                [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
        if (it == _local_time_ranges.end() || it->first != time) {
            return {0, 0};
        }
        return it->second;
    }

    /**
     * @brief Return a contiguous span for entries at @p time when the backing indices are contiguous.
     */
    [[nodiscard]] std::span<TData const> getSpanAtTimeImpl(TimeFrameIndex time) const {
        if (!_source) {
            return {};
        }
        auto const [start, end] = getTimeRangeImpl(time);
        if (start >= end) {
            return {};
        }
        if (_is_contiguous_range) {
            return std::span<TData const>{_source->data().data() + _range_start + start, end - start};
        }

        size_t const src_start = _indices[start];
        for (size_t i = start + 1; i < end; ++i) {
            if (_indices[i] != src_start + (i - start)) {
                return {};
            }
        }
        return std::span<TData const>{_source->data().data() + src_start, end - start};
    }

    [[nodiscard]] size_t getTimeCountImpl() const noexcept {
        if (_is_contiguous_range && _has_contiguous_time_subspan) {
            return _tr_end - _tr_start;
        }
        return _local_time_ranges.size();
    }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const noexcept {
        return RaggedStorageType::View;
    }

    [[nodiscard]] RaggedStorageCache<TData, WithEntityIds> tryGetCacheImpl() const {
        auto make_empty_valid = []() {
            if constexpr (WithEntityIds) {
                return RaggedStorageCache<TData, true>{nullptr, nullptr, nullptr, 0, true};
            } else {
                return RaggedStorageCache<TData, false>{nullptr, nullptr, 0, true};
            }
        };

        auto make_valid = [this](size_t offset, size_t count) {
            if constexpr (WithEntityIds) {
                return RaggedStorageCache<TData, true>{
                        _source->times().data() + offset,
                        _source->data().data() + offset,
                        _source->entityIds().data() + offset,
                        count,
                        true};
            } else {
                return RaggedStorageCache<TData, false>{
                        _source->times().data() + offset,
                        _source->data().data() + offset,
                        count,
                        true};
            }
        };

        if (_is_contiguous_range) {
            if (!_source || _range_start >= _range_end) {
                return make_empty_valid();
            }
            return make_valid(_range_start, _range_end - _range_start);
        }

        if (_indices.empty()) {
            return make_empty_valid();
        }

        size_t const start_idx = _indices[0];
        bool is_contiguous = true;
        for (size_t i = 1; i < _indices.size(); ++i) {
            if (_indices[i] != start_idx + i) {
                is_contiguous = false;
                break;
            }
        }

        if (is_contiguous) {
            return make_valid(start_idx, _indices.size());
        }

        return RaggedStorageCache<TData, WithEntityIds>{};
    }

private:
    void _rebuildContiguousRangeTimeRanges() {
        _local_time_ranges.clear();
        if (!_source || _range_start >= _range_end) {
            return;
        }
        bool is_sorted = true;
        size_t const n = _range_end - _range_start;
        size_t i = 0;
        while (i < n) {
            TimeFrameIndex const time = _source->getTime(_range_start + i);
            size_t const start = i;
            ++i;
            while (i < n && _source->getTime(_range_start + i) == time) {
                ++i;
            }
            if (!_local_time_ranges.empty() && time <= _local_time_ranges.back().first) {
                is_sorted = false;
            }
            _local_time_ranges.emplace_back(time, std::pair<size_t, size_t>{start, i});
        }
        if (!is_sorted) {
            std::sort(
                    _local_time_ranges.begin(),
                    _local_time_ranges.end(),
                    [](RaggedTimeRangeEntry const & a, RaggedTimeRangeEntry const & b) {
                        return a.first < b.first;
                    });
        }
    }

    void _rebuildSparseAccelerators() {
        if constexpr (WithEntityIds) {
            this->_local_entity_ids.clear();
        }
        _local_time_ranges.clear();
        if (!_source || _indices.empty()) {
            if constexpr (WithEntityIds) {
                this->_local_entity_index.resetEmpty();
            }
            return;
        }

        if constexpr (WithEntityIds) {
            this->_local_entity_ids.resize(_indices.size(), EntityId{0});
            for (size_t i = 0; i < _indices.size(); ++i) {
                this->_local_entity_ids[i] = _source->getEntityId(_indices[i]);
            }
            this->_local_entity_index.rebuildMetadataFromSpan(this->_local_entity_ids);
        }

        bool is_sorted = true;
        size_t i = 0;
        while (i < _indices.size()) {
            TimeFrameIndex const time = _source->getTime(_indices[i]);
            size_t const start = i;
            ++i;
            while (i < _indices.size() && _source->getTime(_indices[i]) == time) {
                ++i;
            }
            if (!_local_time_ranges.empty() && time <= _local_time_ranges.back().first) {
                is_sorted = false;
            }
            _local_time_ranges.emplace_back(time, std::pair<size_t, size_t>{start, i});
        }
        if (!is_sorted) {
            std::sort(
                    _local_time_ranges.begin(),
                    _local_time_ranges.end(),
                    [](RaggedTimeRangeEntry const & a, RaggedTimeRangeEntry const & b) {
                        return a.first < b.first;
                    });
        }
    }

    std::shared_ptr<OwningRaggedStorage<TData, WithEntityIds> const> _source;
    mutable std::vector<size_t> _indices;
    mutable std::atomic<bool> _indices_materialized{false};
    mutable std::mutex _lazy_cache_mutex{};
    std::vector<RaggedTimeRangeEntry> _local_time_ranges;
    mutable std::vector<RaggedTimeRangeEntry> _rebased_time_ranges;
    mutable std::atomic<bool> _rebased_time_ranges_ready{false};
    bool _is_contiguous_range{true};
    bool _has_contiguous_time_subspan{true};
    size_t _range_start{0};
    size_t _range_end{0};
    size_t _tr_start{0};
    size_t _tr_end{0};
};

#endif// VIEW_RAGGED_STORAGE_HPP

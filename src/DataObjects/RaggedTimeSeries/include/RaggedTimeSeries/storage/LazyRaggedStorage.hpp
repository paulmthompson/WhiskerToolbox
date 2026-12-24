/**
 * @file LazyRaggedStorage.hpp
 * @brief Lazy range-evaluated storage backend for RaggedTimeSeries::createFromView.
 *
 * Wraps an arbitrary random-access range view that computes entries on demand without
 * materializing an owning payload buffer. Supports both entity-bearing tuples
 * `(TimeFrameIndex, EntityId, TData)` when `WithEntityIds == true` and non-entity pairs
 * `(TimeFrameIndex, TData)` (or element handles exposing `.time()` and `.value()`/`.data()`)
 * when `WithEntityIds == false`.
 *
 * @note Owns the moved-in view and flat sorted `_time_ranges` lookup index; returned payload
 *       references are backed by an internal per-instance cache slot and are invalidated by
 *       subsequent `getData()` calls on the same storage instance.
 */

#ifndef LAZY_RAGGED_STORAGE_HPP
#define LAZY_RAGGED_STORAGE_HPP

#include "RaggedTimeSeries/storage/RaggedStorageBase.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace detail {

template<bool WithEntityIds>
struct LazyRaggedEntityIndex;

template<>
struct LazyRaggedEntityIndex<true> {
    std::unordered_map<EntityId, size_t> _entity_to_index;
};

template<>
struct LazyRaggedEntityIndex<false> {};

}// namespace detail

/**
 * @brief Lazy ragged storage that computes values on demand from a random-access view.
 *
 * @tparam TData The payload type stored per entry
 * @tparam ViewType Random-access range view yielding entry tuples/pairs
 * @tparam WithEntityIds Whether entries include `EntityId` tracking
 */
template<typename TData, typename ViewType, bool WithEntityIds = true>
class LazyRaggedStorage
    : public RaggedStorageBase<LazyRaggedStorage<TData, ViewType, WithEntityIds>, TData, WithEntityIds>,
      private detail::LazyRaggedEntityIndex<WithEntityIds> {
public:
    explicit LazyRaggedStorage(ViewType view, size_t num_elements)
        : _view(std::move(view)),
          _num_elements(num_elements) {
        static_assert(std::ranges::random_access_range<ViewType>,
                      "LazyRaggedStorage requires random access range");
        _buildLocalIndices();
    }

    // ========== CRTP Implementation ==========

    [[nodiscard]] size_t sizeImpl() const { return _num_elements; }

    [[nodiscard]] TimeFrameIndex getTimeImpl(size_t idx) const {
        auto element = _view[idx];
        return _extractTime(element);
    }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const {
        auto element = _view[idx];
        if constexpr (WithEntityIds) {
            if constexpr (requires { std::get<2>(element).get(); }) {
                _cached_data = std::get<2>(element).get();
            } else {
                _cached_data = std::get<2>(element);
            }
        } else {
            if constexpr (requires { element.data(); }) {
                _cached_data = element.data();
            } else if constexpr (requires { element.value(); }) {
                _cached_data = element.value();
            } else if constexpr (requires { element.second.get(); }) {
                _cached_data = element.second.get();
            } else if constexpr (requires { element.second; }) {
                _cached_data = element.second;
            } else if constexpr (requires { std::get<1>(element).get(); }) {
                _cached_data = std::get<1>(element).get();
            } else {
                _cached_data = std::get<1>(element);
            }
        }
        return _cached_data;
    }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const
        requires(WithEntityIds)
    {
        auto element = _view[idx];
        return std::get<1>(element);
    }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const
        requires(WithEntityIds)
    {
        if (id == EntityId(0)) {
            return std::nullopt;
        }
        auto const it = this->_entity_to_index.find(id);
        return it != this->_entity_to_index.end() ? std::optional{it->second} : std::nullopt;
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        auto const it = std::lower_bound(
                _time_ranges.begin(),
                _time_ranges.end(),
                time,
                [](RaggedTimeRangeEntry const & entry, TimeFrameIndex t) { return entry.first < t; });
        if (it == _time_ranges.end() || it->first != time) {
            return {0, 0};
        }
        return it->second;
    }

    [[nodiscard]] std::span<TData const> getSpanAtTimeImpl(TimeFrameIndex /*time*/) const {
        return {};
    }

    [[nodiscard]] size_t getTimeCountImpl() const { return _time_ranges.size(); }

    [[nodiscard]] std::span<RaggedTimeRangeEntry const> timeRanges() const {
        return _time_ranges;
    }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::Lazy; }

    [[nodiscard]] RaggedStorageCache<TData, WithEntityIds> tryGetCacheImpl() const {
        return RaggedStorageCache<TData, WithEntityIds>{};
    }

    [[nodiscard]] ViewType const & getView() const {
        return _view;
    }

private:
    template<typename Elem>
    [[nodiscard]] static TimeFrameIndex _extractTime(Elem const & element) {
        if constexpr (WithEntityIds) {
            return std::get<0>(element);
        } else {
            if constexpr (requires { element.time(); }) {
                return element.time();
            } else if constexpr (requires { element.first; }) {
                return element.first;
            } else {
                return std::get<0>(element);
            }
        }
    }

    void _buildLocalIndices() {
        if constexpr (WithEntityIds) {
            this->_entity_to_index.clear();
        }
        _time_ranges.clear();

        if (_num_elements == 0) {
            return;
        }

        [[maybe_unused]] bool entity_map_reserved = false;
        bool is_sorted = true;
        size_t i = 0;
        while (i < _num_elements) {
            auto first_elem = _view[i];
            TimeFrameIndex const time = _extractTime(first_elem);
            size_t const start = i;

            if constexpr (WithEntityIds) {
                EntityId const eid = std::get<1>(first_elem);
                if (eid != EntityId(0)) {
                    if (!entity_map_reserved) {
                        this->_entity_to_index.reserve(_num_elements);
                        entity_map_reserved = true;
                    }
                    this->_entity_to_index[eid] = i;
                }
            }

            ++i;
            while (i < _num_elements) {
                auto elem = _view[i];
                if (_extractTime(elem) != time) {
                    break;
                }
                if constexpr (WithEntityIds) {
                    EntityId const eid = std::get<1>(elem);
                    if (eid != EntityId(0)) {
                        if (!entity_map_reserved) {
                            this->_entity_to_index.reserve(_num_elements);
                            entity_map_reserved = true;
                        }
                        this->_entity_to_index[eid] = i;
                    }
                }
                ++i;
            }

            if (!_time_ranges.empty() && time <= _time_ranges.back().first) {
                is_sorted = false;
            }
            _time_ranges.emplace_back(time, std::pair<size_t, size_t>{start, i});
        }

        if (!is_sorted) {
            std::sort(
                    _time_ranges.begin(),
                    _time_ranges.end(),
                    [](RaggedTimeRangeEntry const & a, RaggedTimeRangeEntry const & b) {
                        return a.first < b.first;
                    });
        }
    }

    ViewType _view;
    size_t _num_elements;
    std::vector<RaggedTimeRangeEntry> _time_ranges;
    mutable TData _cached_data;
};

#endif// LAZY_RAGGED_STORAGE_HPP

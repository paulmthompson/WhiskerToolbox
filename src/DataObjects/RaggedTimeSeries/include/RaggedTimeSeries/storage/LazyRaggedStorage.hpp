/**
 * @file LazyRaggedStorage.hpp
 * @brief Lazy range-evaluated storage backend for RaggedTimeSeries::createFromView.
 */

#ifndef LAZY_RAGGED_STORAGE_HPP
#define LAZY_RAGGED_STORAGE_HPP

#include "RaggedTimeSeries/storage/RaggedStorageBase.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <ranges>
#include <tuple>
#include <unordered_map>
#include <utility>

/**
 * @brief Lazy ragged storage that computes values on-demand from a random-access view
 *
 * Works with any random-access range yielding tuples of `(TimeFrameIndex, EntityId, TData)`.
 *
 * @tparam TData The data type stored (e.g., `Mask2D`, `Line2D`, `Point2D<float>`)
 * @tparam ViewType Type of the random-access range view
 */
template<typename TData, typename ViewType>
class LazyRaggedStorage : public RaggedStorageBase<LazyRaggedStorage<TData, ViewType>, TData> {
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
        return std::get<0>(element);
    }

    [[nodiscard]] TData const & getDataImpl(size_t idx) const {
        auto element = _view[idx];
        if constexpr (requires { std::get<2>(element).get(); }) {
            _cached_data = std::get<2>(element).get();
        } else {
            _cached_data = std::get<2>(element);
        }
        return _cached_data;
    }

    [[nodiscard]] EntityId getEntityIdImpl(size_t idx) const {
        auto element = _view[idx];
        return std::get<1>(element);
    }

    [[nodiscard]] std::optional<size_t> findByEntityIdImpl(EntityId id) const {
        if (id == EntityId(0)) {
            return std::nullopt;
        }
        auto it = _entity_to_index.find(id);
        return it != _entity_to_index.end() ? std::optional{it->second} : std::nullopt;
    }

    [[nodiscard]] std::pair<size_t, size_t> getTimeRangeImpl(TimeFrameIndex time) const {
        auto it = _time_ranges.find(time);
        return it != _time_ranges.end() ? it->second : std::pair<size_t, size_t>{0, 0};
    }

    [[nodiscard]] size_t getTimeCountImpl() const { return _time_ranges.size(); }

    [[nodiscard]] RaggedStorageType getStorageTypeImpl() const { return RaggedStorageType::Lazy; }

    [[nodiscard]] RaggedStorageCache<TData> tryGetCacheImpl() const {
        return RaggedStorageCache<TData>{};
    }

    [[nodiscard]] ViewType const & getView() const {
        return _view;
    }

private:
    void _buildLocalIndices() {
        _entity_to_index.clear();
        _time_ranges.clear();

        bool entity_map_reserved = false;
        for (size_t i = 0; i < _num_elements; ++i) {
            auto element = _view[i];
            TimeFrameIndex const time = std::get<0>(element);
            EntityId const eid = std::get<1>(element);

            if (eid != EntityId(0)) {
                if (!entity_map_reserved) {
                    _entity_to_index.reserve(_num_elements);
                    entity_map_reserved = true;
                }
                _entity_to_index[eid] = i;
            }

            auto it = _time_ranges.find(time);
            if (it == _time_ranges.end()) {
                _time_ranges[time] = {i, i + 1};
            } else {
                it->second.second = i + 1;
            }
        }
    }

    ViewType _view;
    size_t _num_elements;

    std::unordered_map<EntityId, size_t> _entity_to_index;
    std::map<TimeFrameIndex, std::pair<size_t, size_t>> _time_ranges;

    mutable TData _cached_data;
};

#endif// LAZY_RAGGED_STORAGE_HPP

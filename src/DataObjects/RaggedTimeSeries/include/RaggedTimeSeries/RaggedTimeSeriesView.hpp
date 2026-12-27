/**
 * @file RaggedTimeSeriesView.hpp
 * @brief Lightweight C++20 `std::ranges::view_interface` wrapper over a `RaggedTimeSeries`.
 *
 * `RaggedTimeSeries::elements()` returns a prvalue `transform_view` whose `begin()` and `end()`
 * iterators must originate from the same view instance to remain comparable. `RaggedTimeSeriesView`
 * caches that range lazily by value inside a small non-owning wrapper so callers can pass ragged
 * series directly to range pipelines, algorithms, and concept checks expecting a reusable
 * `std::ranges::view`.
 *
 * @note Owns only a non-owning pointer to the source `RaggedTimeSeries` and a lazily initialized
 *       cached `elements()` range; it does not extend the lifetime of the underlying series or
 *       provide Copy-on-Write storage ownership.
 */

#ifndef RAGGED_TIME_SERIES_VIEW_HPP
#define RAGGED_TIME_SERIES_VIEW_HPP

#include "RaggedTimeSeries/RaggedTimeSeries.hpp"

#include <cstddef>
#include <optional>
#include <ranges>
#include <utility>

/**
 * @brief Non-owning `std::ranges::view_interface` adapter over `RaggedTimeSeries::elements()`.
 *
 * Lazily caches the underlying `elements()` view on first `begin()`/`end()` access so iterator
 * pairs remain compatible across repeated range traversals.
 *
 * @tparam TData The payload type stored in each entry.
 * @tparam WithEntityIds Whether per-entry `EntityId` tracking is enabled.
 */
template<typename TData, bool WithEntityIds>
class RaggedTimeSeriesView
    : public std::ranges::view_interface<RaggedTimeSeriesView<TData, WithEntityIds>> {
public:
    /// Underlying flattened range view type produced by `RaggedTimeSeries::elements()`.
    using ElementsView =
            decltype(std::declval<RaggedTimeSeries<TData, WithEntityIds> const &>().elements());

private:
    // Cached by value so begin()/end() return iterators from the same range instance;
    // mutable because begin()/end() are const while initialization is deferred.
    mutable std::optional<ElementsView> _cached_view;
    RaggedTimeSeries<TData, WithEntityIds> const * _ts = nullptr;

    void ensureView() const {
        if (!_cached_view.has_value() && _ts != nullptr) {
            _cached_view.emplace(_ts->elements());
        }
    }

public:
    RaggedTimeSeriesView() = default;
    explicit RaggedTimeSeriesView(RaggedTimeSeries<TData, WithEntityIds> const & ts)
        : _ts(&ts) {}

    [[nodiscard]] auto begin() const {
        ensureView();
        if (_cached_view.has_value()) {
            return _cached_view->begin();
        }
        return std::ranges::iterator_t<ElementsView>{};
    }

    [[nodiscard]] auto end() const {
        ensureView();
        if (_cached_view.has_value()) {
            return _cached_view->end();
        }
        return std::ranges::sentinel_t<ElementsView>{};
    }

    /// Convenience alias for `elements()` returning flattened zero-copy element handles.
    [[nodiscard]] auto flatten() const { return _ts->elements(); }

    /// Return the underlying flattened zero-copy element range.
    [[nodiscard]] auto elements() const { return _ts->elements(); }

    /// Total number of entries in the referenced series (`0` if default-constructed).
    [[nodiscard]] std::size_t size() const { return _ts ? _ts->getTotalEntryCount() : 0; }

    /// True iff the view references no entries.
    [[nodiscard]] bool empty() const { return size() == 0; }
};

template<typename TData, bool WithEntityIds>
auto RaggedTimeSeries<TData, WithEntityIds>::view() const {
    return RaggedTimeSeriesView<TData, WithEntityIds>(*this);
}

#endif// RAGGED_TIME_SERIES_VIEW_HPP

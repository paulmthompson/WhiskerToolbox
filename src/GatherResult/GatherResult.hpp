#ifndef GATHER_RESULT_HPP
#define GATHER_RESULT_HPP

/**
 * @file GatherResult.hpp
 * @brief Container for collected views created by gather operations
 *
 * This file provides the GatherResult template class and gather() function for
 * creating collections of view-backed data types from interval alignments.
 *
 * ## Overview
 *
 * GatherResult is designed for operations like raster plots, trial-aligned analysis,
 * and other scenarios where you need to create many views of a source data type
 * based on alignment intervals. Unlike registering each view in DataManager,
 * GatherResult keeps the collection self-contained.
 *
 * ## Key Features
 *
 * - **Zero-copy views**: Each element is a view into the source data
 * - **Range interface**: Standard begin()/end() for range-based for loops
 * - **Transform helper**: Apply functions to all views with transform()
 * - **Source tracking**: Access to source data and alignment intervals
 * - **Self-contained**: Does not pollute DataManager's registry
 *
 * ## Supported Types
 *
 * Any type T that has a static createView() method with signature:
 * @code
 * static std::shared_ptr<T> createView(
 *     std::shared_ptr<T const> source,
 *     ClockTicks start,
 *     ClockTicks end);
 * @endcode
 *
 * This includes:
 * - AnalogTimeSeries
 * - RaggedAnalogTimeSeries
 * - DigitalEventSeries
 * - DigitalIntervalSeries
 * - MaskData, LineData, PointData (via RaggedTimeSeries::createView)
 *
 * ## Example Usage
 *
 * @code
 * // Create raster plot data from spike times aligned to trial intervals
 * auto spikes = dm->getData<DigitalEventSeries>("spikes");
 * auto trials = dm->getData<DigitalIntervalSeries>("trials");
 *
 * auto raster = gather(spikes, trials);
 *
 * // Iterate over trial-aligned spike views
 * for (auto const& trial_spikes : raster) {
 *     for (auto event : trial_spikes->view()) {
 *         // Each event retains its EntityId from the source
 *     }
 * }
 *
 * // Apply analysis to all trials
 * auto spike_counts = raster.transform([](auto const& trial) {
 *     return trial->size();
 * });
 *
 * // Get the interval for a specific trial
 * Interval trial_3_interval = raster.intervalAt(3);
 * @endcode
 *
 * @see DigitalIntervalSeries for alignment interval storage
 * @see DigitalEventSeries::createView() for event series views
 * @see AnalogTimeSeries::createView() for analog series views
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

// =============================================================================
// Concepts for View Creation
// =============================================================================

namespace Neuralyzer::Gather {

/**
 * @brief Concept for types that support physical ClockTicks zero-copy view creation.
 */
template<typename T>
concept ClockTicksViewableDataType = requires(
        std::shared_ptr<T> source,
        ClockTicks start,
        ClockTicks end) {
    { T::createView(source, start, end) } -> std::same_as<std::shared_ptr<T>>;
};

/**
 * @brief Concept for types that define an element_type alias
 *
 * Data containers that expose their element type (e.g., ClockTicksWithId for DigitalEventSeries)
 * satisfy this concept. This enables type-safe pipeline binding.
 */
template<typename T>
concept HasElementType = requires {
    typename T::element_type;
};

/**
 * @brief Helper to get element type from a data container
 *
 * Provides compile-time mapping from container types to their element types.
 * - DigitalEventSeries → ClockTicksWithId
 * - AnalogTimeSeries → AnalogTimeSeries::TimeValuePoint
 * - Types with element_type alias → T::element_type
 */
template<typename T>
struct element_type_of {
    // Primary template: attempt to use T::element_type if available
    using type = typename T::element_type;
};

// Specialization for RaggedTimeSeries-derived containers (RaggedAnalogTimeSeries, PointData, LineData, MaskData)
template<typename T>
    requires(!HasElementType<T>) && requires { typename T::RaggedElement; }
struct element_type_of<T> {
    using type = typename T::RaggedElement;
};

// Specialization: DigitalEventSeries uses ClockTicksWithId
template<>
struct element_type_of<DigitalEventSeries> {
    using type = ClockTicksWithId;
};

// Specialization: AnalogTimeSeries uses TimeValuePoint
template<>
struct element_type_of<AnalogTimeSeries> {
    using type = AnalogTimeSeries::TimeValuePoint;
};

// Specialization: DigitalIntervalSeries uses ClockTicksIntervalWithId
template<>
struct element_type_of<DigitalIntervalSeries> {
    using type = ClockTicksIntervalWithId;
};

template<typename T>
using element_type_of_t = typename element_type_of<T>::type;

/**
 * @brief Convert an interval from one TimeFrame coordinate system to another.
 *
 * @param interval TimeFrameInterval expressed in @p from_time_frame indices
 * @param from_time_frame TimeFrame that owns @p interval coordinates
 * @param to_time_frame TimeFrame used by the source data being queried
 * @return TimeFrameInterval expressed in @p to_time_frame indices
 *
 * @pre @p from_time_frame and @p to_time_frame are valid TimeFrame references.
 * @post Returned bounds are expressed in @p to_time_frame coordinates.
 */
[[nodiscard]] inline TimeFrameInterval convertIntervalToTimeFrame(
        TimeFrameInterval const & interval,
        TimeFrame const & from_time_frame,
        TimeFrame const & to_time_frame) {
    auto [converted_start, converted_end] = convertTimeFrameRange(
            TimeFrameIndex(interval.start),
            TimeFrameIndex(interval.end),
            from_time_frame,
            to_time_frame);
    return TimeFrameInterval{converted_start, converted_end};
}

/**
 * @brief Convert prepared gather-window bounds to source-data query bounds.
 *
 * @param interval Window bounds in the interval series TimeFrame
 * @param interval_time_frame Non-null TimeFrame from the interval/window series
 * @param source_time_frame Non-null TimeFrame from the source data
 * @return Query interval in source-data TimeFrame coordinates
 *
 * @pre Prepared gather windows and source data must both carry non-null TimeFrames.
 * @post Returned bounds are expressed in the source data TimeFrame.
 */
[[nodiscard]] inline TimeFrameInterval convertPreparedWindowToSourceInterval(
        TimeFrameInterval const & interval,
        std::shared_ptr<TimeFrame> const & interval_time_frame,
        std::shared_ptr<TimeFrame> const & source_time_frame) {
    assert(interval_time_frame && "convertPreparedWindowToSourceInterval: interval TimeFrame must not be null");
    assert(source_time_frame && "convertPreparedWindowToSourceInterval: source TimeFrame must not be null");

    if (!interval_time_frame || !source_time_frame) {
        throw std::invalid_argument(
                "convertPreparedWindowToSourceInterval: prepared windows and source data must have TimeFrames");
    }

    return convertIntervalToTimeFrame(interval, *interval_time_frame, *source_time_frame);
}

}// namespace Neuralyzer::Gather

// =============================================================================
// GatherResult Template
// =============================================================================

/**
 * @brief Container for collected views created by gather operations
 *
 * GatherResult holds a collection of view-backed (or copied) data objects
 * created by aligning a source to a set of intervals. It provides a range
 * interface for iteration and convenience methods for analysis.
 *
 * @tparam T The data type (e.g., DigitalEventSeries, AnalogTimeSeries)
 */
template<typename T>
class GatherResult {
public:
    using value_type = std::shared_ptr<T>;
    using const_iterator = typename std::vector<value_type>::const_iterator;
    using size_type = typename std::vector<value_type>::size_type;

    /// Element type yielded by view iteration (e.g., ClockTicksWithId for DigitalEventSeries)
    using element_type = Neuralyzer::Gather::element_type_of_t<T>;

    // ========== Constructors ==========

    /**
     * @brief Default constructor - creates an empty GatherResult
     */
    GatherResult() = default;

    // ========== Factory Methods ==========

    /**
     * @brief Create GatherResult from source and alignment intervals.
     *
     * Creates a view for each interval in the alignment series. Each view
     * references the source data without copying.
     *
     * @param source Source data to create views from
     * @param windows Alignment intervals (each interval becomes one view)
     * @param alignment_points Optional row-aligned alignment events
     * @return GatherResult containing views for each interval
     *
     * @note Requires T to satisfy ClockTicksViewableDataType.
     */
    template<typename U = T>
        requires Neuralyzer::Gather::ClockTicksViewableDataType<U>
    static GatherResult create(
            std::shared_ptr<U> source,
            std::shared_ptr<DigitalIntervalSeries const> windows,
            std::shared_ptr<DigitalEventSeries const> alignment_points = nullptr) {
        return _createFromPreparedWindows<U>(
                std::move(source),
                std::move(windows),
                std::move(alignment_points));
    }

    /**
     * @brief Create GatherResult directly from an ordered span of physical `ClockTicksInterval` windows.
     *
     * Preserves the exact caller-supplied row ordering `0 .. row_windows.size() - 1` without
     * constructing an intermediate `DigitalIntervalSeries` (which auto-sorts by interval start)
     * and without quantizing sub-frame `ClockTicks` offsets onto a coarser window `TimeFrame`.
     *
     * @param source Non-null source container to slice zero-copy views from
     * @param row_windows Physical `ClockTicksInterval` bounds `[start, end]` (or `[start, end)` when @p half_open is true) for each output row
     * @param alignment_ticks Optional per-row alignment anchor ticks (`empty()` defaults to `row_windows[i].start`)
     * @param half_open When true, slices views over inclusive `[start, end - 1]` (or empty when `start >= end`) so contiguous bins never double-count right-boundary events, while `clockWindows()` retains the logical @p row_windows bounds
     * @return GatherResult containing one view per entry in @p row_windows in identical order
     * @throws std::invalid_argument if @p source is null or non-empty @p alignment_ticks size mismatches @p row_windows
     */
    template<typename U = T>
        requires Neuralyzer::Gather::ClockTicksViewableDataType<U>
    [[nodiscard]] static GatherResult createFromClockTicksWindows(
            std::shared_ptr<U> source,
            std::span<ClockTicksInterval const> row_windows,
            std::span<ClockTicks const> alignment_ticks = {},
            bool half_open = false) {
        if (!source) {
            throw std::invalid_argument(
                    "GatherResult::createFromClockTicksWindows: source must not be null");
        }
        if (!alignment_ticks.empty() && alignment_ticks.size() != row_windows.size()) {
            throw std::invalid_argument(
                    "GatherResult::createFromClockTicksWindows: alignment_ticks size must match row_windows size");
        }

        GatherResult result;
        result._source = std::move(source);
        if constexpr (requires { result._source->version(); }) {
            result._source_version = result._source->version();
        }

        std::size_t const n = row_windows.size();
        result._views.reserve(n);
        result._query_intervals.reserve(n);
        result._clock_windows.assign(row_windows.begin(), row_windows.end());
        result._clock_alignment_ticks.reserve(n);

        auto const source_tf = result._source->getTimeFrame();
        bool const has_source_clock = (source_tf != nullptr && source_tf->getTotalFrameCount() > 0);

        for (std::size_t i = 0; i < n; ++i) {
            ClockTicksInterval const & win = row_windows[i];
            ClockTicksInterval const view_win =
                    !half_open
                            ? win
                            : ((win.start < win.end)
                                       ? ClockTicksInterval{win.start, ClockTicks{win.end.getValue() - 1}}
                                       : ClockTicksInterval{ClockTicks{1}, ClockTicks{0}});
            result._clock_alignment_ticks.push_back(
                    alignment_ticks.empty() ? win.start : alignment_ticks[i]);
            if (has_source_clock) {
                result._query_intervals.push_back(TimeFrameInterval{
                        source_tf->getIndexAtTime(win.start),
                        source_tf->getIndexAtTime(win.end)});
            } else {
                result._query_intervals.push_back(TimeFrameInterval{
                        TimeFrameIndex{win.start.getValue()},
                        TimeFrameIndex{win.end.getValue()}});
            }
            result._views.push_back(U::createView(result._source, view_win.start, view_win.end));
        }

        return result;
    }

    /**
     * @brief Create a GatherResult from already-created row DataObjects.
     *
     * @param rows Row-aligned DataObjects in display order
     * @param windows Optional row-window metadata with the same row count
     * @param alignment_points Optional row-aligned alignment events with the same row count
     * @return GatherResult that owns row pointers and optional metadata
     *
     * @pre Every row pointer must be non-null.
     * @pre If supplied, @p windows and @p alignment_points must match @p rows size.
     * @post The returned result has no direct-gather source provenance.
     */
    [[nodiscard]] static GatherResult fromRows(
            std::vector<value_type> rows,
            std::shared_ptr<DigitalIntervalSeries const> windows = nullptr,
            std::shared_ptr<DigitalEventSeries const> alignment_points = nullptr) {
        _validateRowInputs(rows, windows, alignment_points);

        GatherResult result;
        result._views = std::move(rows);
        if (windows) {
            result._windows_source_ref = windows;
            result._windows_version = windows->version();
            result._windows = DigitalIntervalSeries::createFullView(windows);
        }
        if (alignment_points) {
            result._alignment_source_ref = alignment_points;
            result._alignment_version = alignment_points->version();
            result._alignment_points = DigitalEventSeries::createFullView(alignment_points);
        }
        result._query_intervals = _queryIntervalsFromWindows(result._windows);
        assert(!result._windows || result._windows->size() == result._views.size());
        assert(!result._alignment_points || result._alignment_points->size() == result._views.size());
        return result;
    }

    /**
     * @brief Create transformed rows while preserving metadata from another GatherResult.
     *
     * @tparam ParentT Parent row DataObject type
     * @param parent GatherResult that supplies row metadata and ordering
     * @param rows Row DataObjects aligned to the visible order of @p parent
     * @return GatherResult with @p rows and parent row metadata
     *
     * @pre Every row pointer must be non-null.
     * @pre @p rows must have the same row count as @p parent.
     * @post The returned result has no direct-gather source provenance.
     */
    template<typename ParentT>
    [[nodiscard]] static GatherResult fromRowsLike(
            GatherResult<ParentT> const & parent,
            std::vector<value_type> rows) {
        if (rows.size() != parent.size()) {
            throw std::invalid_argument("GatherResult::fromRowsLike: row count must match parent result size");
        }
        _validateRowInputs(rows, parent.windows(), parent.alignmentPoints());

        GatherResult result;
        result._views = std::move(rows);
        result._windows = parent.windows();
        result._alignment_points = parent.alignmentPoints();
        result._query_intervals = parent.intervals();
        result._clock_windows.assign(parent.clockWindows().begin(), parent.clockWindows().end());
        result._clock_alignment_ticks.assign(
                parent.clockAlignmentTicks().begin(),
                parent.clockAlignmentTicks().end());
        if (parent.isReordered()) {
            result._reorder_indices.reserve(parent.size());
            for (size_type i = 0; i < parent.size(); ++i) {
                result._reorder_indices.push_back(parent.originalIndex(i));
            }
        }
        return result;
    }

    // ========== Range Interface ==========

    /**
     * @brief Get iterator to the first view
     */
    [[nodiscard]] const_iterator begin() const noexcept { return _views.begin(); }

    /**
     * @brief Get iterator past the last view
     */
    [[nodiscard]] const_iterator end() const noexcept { return _views.end(); }

    /**
     * @brief Get const iterator to the first view
     */
    [[nodiscard]] const_iterator cbegin() const noexcept { return _views.cbegin(); }

    /**
     * @brief Get const iterator past the last view
     */
    [[nodiscard]] const_iterator cend() const noexcept { return _views.cend(); }

    /**
     * @brief Get the number of views
     */
    [[nodiscard]] size_type size() const noexcept { return _views.size(); }

    /**
     * @brief Check if the result is empty
     */
    [[nodiscard]] bool empty() const noexcept { return _views.empty(); }

    /**
     * @brief Access view at index
     *
     * @param i Index of the view to access
     * @return Reference to the shared_ptr at index i
     */
    [[nodiscard]] value_type const & operator[](size_type i) const { return _views[i]; }

    /**
     * @brief Access view at index with bounds checking
     *
     * @param i Index of the view to access
     * @return Reference to the shared_ptr at index i
     * @throws std::out_of_range if i >= size()
     */
    [[nodiscard]] value_type const & at(size_type i) const { return _views.at(i); }

    /**
     * @brief Get the first view
     */
    [[nodiscard]] value_type const & front() const { return _views.front(); }

    /**
     * @brief Get the last view
     */
    [[nodiscard]] value_type const & back() const { return _views.back(); }

    // ========== Source Access ==========

    /**
     * @brief Get the source data that views were created from
     */
    [[nodiscard]] std::shared_ptr<T> source() { return _source; }

    /**
     * @brief Get the alignment intervals used to create views
     */
    [[nodiscard]] std::vector<TimeFrameInterval> const & intervals() const { return _query_intervals; }

    /**
     * @brief Get the physical `ClockTicksInterval` windows in original (unreordered) row order.
     */
    [[nodiscard]] std::span<ClockTicksInterval const> clockWindows() const noexcept {
        return _clock_windows;
    }

    /**
     * @brief Get the optional physical `ClockTicks` alignment anchors in original (unreordered) row order.
     */
    [[nodiscard]] std::span<ClockTicks const> clockAlignmentTicks() const noexcept {
        return _clock_alignment_ticks;
    }

    /**
     * @brief Get the physical `ClockTicksInterval` at an original (unreordered) row index.
     *
     * @throws std::out_of_range if @p i >= clockWindows().size()
     */
    [[nodiscard]] ClockTicksInterval clockWindowAt(size_type i) const {
        if (i >= _clock_windows.size()) {
            throw std::out_of_range("GatherResult::clockWindowAt: index out of range");
        }
        return _clock_windows[i];
    }

    /**
     * @brief Get the physical `ClockTicksInterval` for a display position in a possibly reordered result.
     */
    [[nodiscard]] ClockTicksInterval clockWindowAtReordered(size_type reordered_idx) const {
        return clockWindowAt(originalIndex(reordered_idx));
    }

    /**
     * @brief Get the frozen prepared gather-window series used to define rows.
     *
     * @return Shared pointer to an immutable CoW snapshot of the prepared windows
     *         (in original, unreordered row order), or nullptr for empty/default results.
     *
     * @post Return value is frozen at gather time and unaffected by subsequent mutations
     *       to the original interval series.
     */
    [[nodiscard]] std::shared_ptr<DigitalIntervalSeries const> windows() const noexcept { return _windows; }

    /**
     * @brief Get the frozen companion alignment-point event series.
     *
     * @return Shared pointer to an immutable CoW snapshot of row-aligned alignment events
     *         (in original, unreordered row order), or nullptr when no companion metadata exists.
     *
     * @post If non-null, the series stays frozen at `size() == _views.size()` even if the
     *       original alignment event series is subsequently mutated.
     */
    [[nodiscard]] std::shared_ptr<DigitalEventSeries const> alignmentPoints() const noexcept { return _alignment_points; }

    /**
     * @brief Check whether any backing source, windows, or alignment series has been mutated since gather().
     *
     * Compares live `version()` counters against the versions recorded when this GatherResult
     * was constructed. Safe to call even if the original alignment/windows series has been
     * destroyed (weak references expire cleanly).
     *
     * @return true if source, windows, or alignment points have incremented their version()
     *         since this GatherResult was created; false otherwise.
     */
    [[nodiscard]] bool isStale() const noexcept {
        if (_source) {
            if constexpr (requires { _source->version(); }) {
                if (_source->version() != _source_version) {
                    return true;
                }
            }
        }
        if (auto const win = _windows_source_ref.lock()) {
            if (win->version() != _windows_version) {
                return true;
            }
        }
        if (auto const ap = _alignment_source_ref.lock()) {
            if (ap->version() != _alignment_version) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Get the interval at an original (unreordered) index (O(1) access)
     *
     * @param i Original row index in [0, size()). For reordered display positions,
     *          use @ref intervalAtReordered().
     * @return The Interval at original index i
     * @throws std::out_of_range if i >= size()
     */
    [[nodiscard]] TimeFrameInterval intervalAt(size_type i) const {
        if (i >= _query_intervals.size()) {
            throw std::out_of_range("GatherResult::intervalAt: index out of range");
        }
        return _query_intervals[i];
    }

    /**
     * @brief Get the alignment time for a specific display-order trial (O(1) access)
     *
     * Returns the time point used for alignment (t=0 reference) for display trial @p i,
     * automatically applying any logical reordering from @ref reorder().
     *
     * Prepared-window gathers with companion alignment points return the
     * companion event time. Gathers without companion alignment metadata return
     * the source-query interval start as a fallback.
     *
     * @param i Display-order trial index in [0, size())
     * @return Alignment time for trial i as ClockTicks
     * @throws std::out_of_range if i >= size()
     */
    [[nodiscard]] ClockTicks alignmentTimeAt(size_type i) const {
        assert(!_alignment_points || _alignment_points->size() == _views.size());
        if (i >= size()) {
            throw std::out_of_range("GatherResult::alignmentTimeAt: index out of range");
        }
        // Handle potential reordering from sortBy()/reorder()
        size_type orig_idx = !_reorder_indices.empty() ? _reorder_indices[i] : i;

        if (_alignment_points) {
            return _alignmentTimeFromCompanionEvent(orig_idx);
        }

        if (orig_idx < _clock_alignment_ticks.size()) {
            return _clock_alignment_ticks[orig_idx];
        }

        if (orig_idx >= _query_intervals.size()) {
            throw std::out_of_range("GatherResult::alignmentTimeAt: no alignment metadata for row");
        }

        // Use the time frame from the query interval
        auto const time_frame = _source->getTimeFrame();
        if (!time_frame) {
            throw std::runtime_error("GatherResult::alignmentTimeAt: query interval time frame must be non-null");
        }
        return time_frame->getTimeAtIndex(_query_intervals[orig_idx].start);
    }

    /**
     * @brief Get the EntityId of the alignment event or interval for display trial @p i (O(1) access).
     *
     * Automatically applies any logical reordering from @ref reorder(). Prefers the
     * companion alignment event's stored EntityId (when non-zero), falling back to the
     * prepared window interval's stored EntityId (when non-zero).
     *
     * @param i Display-order trial index in [0, size()).
     * @return Real EntityId for trial @p i, or std::nullopt if no non-zero EntityId metadata exists.
     * @throws std::out_of_range if i >= size().
     */
    [[nodiscard]] std::optional<EntityId> alignmentEntityIdAt(size_type i) const {
        assert(!_alignment_points || _alignment_points->size() == _views.size());
        assert(!_windows || _windows->size() == _views.size());
        if (i >= size()) {
            throw std::out_of_range("GatherResult::alignmentEntityIdAt: index out of range");
        }
        size_type const orig_idx = !_reorder_indices.empty() ? _reorder_indices[i] : i;

        if (_alignment_points) {
            EntityId const eid = _alignment_points->getStoredEntityId(orig_idx);
            if (eid != EntityId{0}) {
                return eid;
            }
        }
        if (_windows) {
            EntityId const eid = _windows->getStoredEntityId(orig_idx);
            if (eid != EntityId{0}) {
                return eid;
            }
        }
        return std::nullopt;
    }

    // ========== Convenience Methods ==========

    /**
     * @brief Get all views as a ranges-compatible view
     */
    [[nodiscard]] auto views() const {
        return std::views::all(_views);
    }

    /**
     * @brief Apply a function to all views and collect results
     *
     * @tparam F Callable type
     * @param func Function to apply to each view (takes value_type const&)
     * @return Vector of results from applying func to each view
     *
     * @example
     * @code
     * auto spike_counts = raster.transform([](auto const& trial) {
     *     return trial->size();
     * });
     * @endcode
     */
    template<typename F>
    [[nodiscard]] auto transform(F && func) const {
        using ResultType = std::invoke_result_t<F, value_type const &>;
        std::vector<ResultType> results;
        results.reserve(_views.size());
        for (auto const & view: _views) {
            results.push_back(std::invoke(std::forward<F>(func), view));
        }
        return results;
    }

    /**
     * @brief Apply a function to all views with interval access
     *
     * @tparam F Callable type
     * @param func Function taking (view, interval) pairs
     * @return Vector of results
     *
     * @example
     * @code
     * auto results = raster.transformWithInterval(
     *     [](auto const& trial, TimeFrameInterval const& interval) {
     *         return std::make_pair(trial->size(),
     *                                interval.end.getValue() - interval.start.getValue());
     *     });
     * @endcode
     */
    template<typename F>
    [[nodiscard]] auto transformWithInterval(F && func) const {
        using ResultType = std::invoke_result_t<F, value_type const &, TimeFrameInterval const &>;
        std::vector<ResultType> results;
        results.reserve(_views.size());

        for (size_t idx = 0; idx < _views.size(); ++idx) {
            results.push_back(std::invoke(
                    std::forward<F>(func),
                    _views[idx],
                    intervalAt(idx)));
        }
        return results;
    }

    /**
     * @brief Materialize all views into owning storage
     *
     * If views are backed by view storage, this creates a new GatherResult
     * where each element has owning storage (copies the data).
     *
     * @return New GatherResult with materialized views and preserved trial metadata
     */
    [[nodiscard]] GatherResult materialize() const {
        GatherResult result;
        result._source = _source;
        result._windows = _windows;
        result._alignment_points = _alignment_points;
        result._windows_source_ref = _windows_source_ref;
        result._alignment_source_ref = _alignment_source_ref;
        result._source_version = _source_version;
        result._windows_version = _windows_version;
        result._alignment_version = _alignment_version;
        result._query_intervals = _query_intervals;
        result._clock_windows = _clock_windows;
        result._clock_alignment_ticks = _clock_alignment_ticks;
        result._reorder_indices = _reorder_indices;
        result._views.reserve(_views.size());

        for (auto const & view: _views) {
            if constexpr (requires { view->materialize(); }) {
                result._views.push_back(view->materialize());
            } else {
                // Type doesn't have materialize(), just copy the shared_ptr
                result._views.push_back(view);
            }
        }

        return result;
    }

    /**
     * @brief Create reordered GatherResult using index permutation
     *
     * Creates a new GatherResult with trials in the order specified by indices.
     * The new result shares the same source data and intervals, but views and
     * iteration order follow the provided permutation.
     *
     * @param indices Permutation of trial indices (must be valid permutation of [0, size()))
     * @return New GatherResult with trials in specified order
     * @throws std::invalid_argument if indices has wrong size
     * @throws std::out_of_range if any index is >= size()
     *
     * @example
     * @code
     * auto sort_order = computeSortOrder(result);
     * auto sorted_result = result.reorder(sort_order);
     *
     * // sorted_result[0] is now the trial with smallest reduction value
     * @endcode
     */
    [[nodiscard]] GatherResult reorder(std::vector<size_type> const & indices) const {
        if (indices.size() != size()) {
            throw std::invalid_argument(
                    "GatherResult::reorder: indices size must match result size");
        }

        GatherResult result;
        result._source = _source;
        // Note: We keep the original intervals - reordering is logical only
        result._windows = _windows;
        result._alignment_points = _alignment_points;
        result._windows_source_ref = _windows_source_ref;
        result._alignment_source_ref = _alignment_source_ref;
        result._source_version = _source_version;
        result._windows_version = _windows_version;
        result._alignment_version = _alignment_version;
        result._query_intervals = _query_intervals;
        result._clock_windows = _clock_windows;
        result._clock_alignment_ticks = _clock_alignment_ticks;
        result._views.reserve(size());
        result._reorder_indices = indices;// Store the reorder mapping

        for (auto idx: indices) {
            if (idx >= size()) {
                throw std::out_of_range(
                        "GatherResult::reorder: index out of range");
            }
            result._views.push_back(_views[idx]);
        }

        return result;
    }

    /**
     * @brief Get the original trial index for a position in a reordered result
     *
     * After reordering, this returns the original trial index for a given
     * position in the reordered sequence.
     *
     * @param reordered_idx Index in the reordered result
     * @return Original trial index, or reordered_idx if not reordered
     */
    [[nodiscard]] size_type originalIndex(size_type reordered_idx) const {
        if (reordered_idx >= size()) {
            throw std::out_of_range("GatherResult::originalIndex: index out of range");
        }
        if (_reorder_indices.empty()) {
            return reordered_idx;// Not reordered
        }
        return _reorder_indices[reordered_idx];
    }

    /**
     * @brief Check if this result has been reordered
     */
    [[nodiscard]] bool isReordered() const noexcept {
        return !_reorder_indices.empty();
    }

    /**
     * @brief Get the interval for a position in a reordered result
     *
     * This is the interval from the original trial, not the reordered position.
     * Use originalIndex() to map reordered position to original trial index.
     *
     * @param reordered_idx Index in the (possibly reordered) result
     * @return The Interval for the original trial at this position
     */
    [[nodiscard]] TimeFrameInterval intervalAtReordered(size_type reordered_idx) const {
        return intervalAt(originalIndex(reordered_idx));
    }

private:
    /**
     * @brief Validate row-synthesis inputs and optional row metadata.
     *
     * @pre Every row pointer must be non-null.
     * @pre Optional metadata series must have the same row count as @p rows.
     * @post Throws `std::invalid_argument` if any runtime precondition is violated.
     */
    static void _validateRowInputs(
            std::vector<value_type> const & rows,
            std::shared_ptr<DigitalIntervalSeries const> const & windows,
            std::shared_ptr<DigitalEventSeries const> const & alignment_points) {
        auto const has_null_row = std::ranges::any_of(rows, [](auto const & row) {
            return row == nullptr;
        });

        if (has_null_row) {
            throw std::invalid_argument("GatherResult::fromRows: rows must not contain null pointers");
        }
        if (windows && windows->size() != rows.size()) {
            throw std::invalid_argument("GatherResult::fromRows: window count must match row count");
        }
        if (alignment_points && alignment_points->size() != rows.size()) {
            throw std::invalid_argument("GatherResult::fromRows: alignment point count must match row count");
        }
    }

    /**
     * @brief Extract compatibility interval metadata from prepared windows.
     *
     * @pre @p windows may be null.
     * @post Returns empty metadata when @p windows is null.
     */
    [[nodiscard]] static std::vector<TimeFrameInterval> _queryIntervalsFromWindows(
            std::shared_ptr<DigitalIntervalSeries const> const & windows) {
        std::vector<TimeFrameInterval> intervals;
        if (!windows) {
            return intervals;
        }

        intervals.reserve(windows->size());
        for (size_t i = 0; i < windows->size(); ++i) {
            intervals.push_back(windows->getStoredInterval(i));
        }
        return intervals;
    }

    /**
     * @brief Validate source, windows, and optional companion alignment points.
     *
     * @pre `windows` must be non-null. Direct gather creation also requires a non-null source.
     * @post Throws `std::invalid_argument` if any runtime precondition is violated.
     */
    template<typename U>
    static void _validatePreparedGatherInputs(
            std::shared_ptr<U> const & source,
            std::shared_ptr<DigitalIntervalSeries const> const & windows,
            std::shared_ptr<DigitalEventSeries const> const & alignment_points) {
        if (!source || !windows) {
            throw std::invalid_argument("GatherResult::create: source and windows must not be null");
        }
        if (alignment_points && alignment_points->size() != windows->size()) {
            throw std::invalid_argument(
                    "GatherResult::create: alignment point count must match window count");
        }
        if (!source->getTimeFrame() || !windows->getTimeFrame()) {
            throw std::invalid_argument(
                    "convertPreparedWindowToSourceInterval: prepared windows and source data must have TimeFrames");
        }
    }

    /**
     * @brief Create a GatherResult from prepared windows and optional alignment points.
     *
     * @pre `source` and `windows` must be non-null. If supplied, `alignment_points`
     *      must have the same row count as `windows`.
     * @post Rows are created from source-query intervals while prepared metadata is retained.
     */
    template<typename U>
    static GatherResult _createFromPreparedWindows(
            std::shared_ptr<U> source,
            std::shared_ptr<DigitalIntervalSeries const> windows,
            std::shared_ptr<DigitalEventSeries const> alignment_points) {
        _validatePreparedGatherInputs(source, windows, alignment_points);

        GatherResult result;
        result._source = std::move(source);
        if constexpr (requires { result._source->version(); }) {
            result._source_version = result._source->version();
        }
        result._windows_source_ref = windows;
        result._windows_version = windows->version();
        result._windows = DigitalIntervalSeries::createFullView(windows);
        if (alignment_points) {
            result._alignment_source_ref = alignment_points;
            result._alignment_version = alignment_points->version();
            result._alignment_points = DigitalEventSeries::createFullView(alignment_points);
        }
        result._views.reserve(result._windows->size());
        result._query_intervals.reserve(result._windows->size());
        result._clock_windows.reserve(result._windows->size());

        auto const source_tf = result._source->getTimeFrame();
        auto const window_tf = result._windows->getTimeFrame();

        for (size_t i = 0; i < result._windows->size(); ++i) {
            TimeFrameInterval const stored = result._windows->getStoredInterval(i);
            auto const query_interval = Neuralyzer::Gather::convertPreparedWindowToSourceInterval(
                    stored,
                    window_tf,
                    source_tf);
            result._query_intervals.push_back(query_interval);
            if (window_tf->getTotalFrameCount() > 0) {
                ClockTicks const w_start = window_tf->getTimeAtIndex(stored.start);
                ClockTicks const w_end = window_tf->getTimeAtIndex(stored.end);
                result._clock_windows.push_back(ClockTicksInterval{w_start, w_end});
                result._views.push_back(U::createView(
                        result._source,
                        w_start,
                        w_end));
            } else {
                ClockTicks const w_start{query_interval.start.getValue()};
                ClockTicks const w_end{query_interval.end.getValue()};
                result._clock_windows.push_back(ClockTicksInterval{w_start, w_end});
                result._views.push_back(U::createView(
                        result._source,
                        w_start,
                        w_end));
            }
        }

        assert(result._windows->size() == result._views.size());
        assert(!result._alignment_points || result._alignment_points->size() == result._views.size());

        return result;
    }

    /**
     * @brief Resolve a companion alignment event for an original row index.
     *
     * @pre `_alignment_points` must be non-null and `original_idx` must be in range.
     * @post Returned time is expressed in physical time units when the alignment series has a TimeFrame.
     */
    [[nodiscard]] ClockTicks _alignmentTimeFromCompanionEvent(size_type original_idx) const {
        assert(_alignment_points && "GatherResult::alignmentTimeAt: alignment points must exist");
        assert(original_idx < _alignment_points->size() &&
               "GatherResult::alignmentTimeAt: row index must be in range");

        auto const alignment_view = _alignment_points->view();
        return alignment_view[original_idx].time();
    }

    std::shared_ptr<T> _source;
    std::shared_ptr<DigitalIntervalSeries const> _windows;
    std::shared_ptr<DigitalEventSeries const> _alignment_points;
    std::weak_ptr<DigitalIntervalSeries const> _windows_source_ref;
    std::weak_ptr<DigitalEventSeries const> _alignment_source_ref;
    std::uint32_t _source_version{0};
    std::uint32_t _windows_version{0};
    std::uint32_t _alignment_version{0};
    std::vector<TimeFrameInterval> _query_intervals;// Source-coordinate intervals used for row creation
    std::vector<ClockTicksInterval> _clock_windows; // Physical ClockTicks windows in original row order
    std::vector<ClockTicks> _clock_alignment_ticks; // Optional physical ClockTicks alignment anchors
    std::vector<value_type> _views;
    std::vector<size_type> _reorder_indices;// Maps reordered position → original index
};

// =============================================================================
// Free Function: gather()
// =============================================================================

/**
 * @brief Create a GatherResult from source data and alignment intervals
 *
 * This is the primary interface for gather operations. It creates a collection
 * of views (or copies) of the source data, one for each alignment interval.
 *
 * @tparam T The source data type
 * @param source Source data to create views from
 * @param intervals Alignment intervals defining the view boundaries
 * @return GatherResult containing one view/copy per interval
 *
 * @example
 * @code
 * // Raster plot: align spikes to trial starts
 * auto spikes = dm->getData<DigitalEventSeries>("spikes");
 * auto trials = dm->getData<DigitalIntervalSeries>("trials");
 * auto raster = gather(spikes, trials);
 *
 * // Process each trial
 * for (size_t i = 0; i < raster.size(); ++i) {
 *     auto& trial = raster[i];
 *     Interval interval = raster.intervalAt(i);
 *     // trial is std::shared_ptr<DigitalEventSeries>
 * }
 * @endcode
 */
template<typename T>
[[nodiscard]] GatherResult<T> gather(
        std::shared_ptr<T> source,
        std::shared_ptr<DigitalIntervalSeries const> windows) {
    return GatherResult<T>::create(std::move(source), std::move(windows));
}

/**
 * @brief Create a GatherResult from source data, prepared windows, and alignment points.
 *
 * @tparam T The source data type
 * @param source Source data to create rows from
 * @param windows Prepared gather windows defining the row bounds
 * @param alignment_points Optional row-aligned alignment events used for trial-relative metadata
 * @return GatherResult containing one row per window
 *
 * @pre `source` and `windows` must be non-null.
 * @pre If non-null, `alignment_points` must have the same row count as `windows`.
 * @post Prepared windows and alignment points are retained as row metadata.
 */
template<typename T>
[[nodiscard]] GatherResult<T> gather(
        std::shared_ptr<T> source,
        std::shared_ptr<DigitalIntervalSeries const> windows,
        std::shared_ptr<DigitalEventSeries const> alignment_points) {
    return GatherResult<T>::create(
            std::move(source),
            std::move(windows),
            std::move(alignment_points));
}

#endif// GATHER_RESULT_HPP

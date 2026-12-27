#ifndef DIGITAL_INTERVAL_SERIES_HPP
#define DIGITAL_INTERVAL_SERIES_HPP

/**
 * @file Digital_Interval_Series.hpp
 * @brief DigitalIntervalSeries class for managing time interval data with entity tracking
 * 
 * This file provides the DigitalIntervalSeries class, which represents a sorted collection
 * of time intervals, where each interval is defined by a start and end TimeFrameIndex
 * (indices into an accompanying TimeFrame) and an EntityId (a unique identifier).
 * 
 * ## Storage Backends
 * 
 * DigitalIntervalSeries supports three storage backends via a type-erased wrapper:
 * 
 * ### Owning Storage (DigitalIntervalStorageType::Owning)
 * - **Default storage type** for newly created series
 * - Owns interval data in Structure-of-Arrays (SoA) layout for cache efficiency
 * - Supports all mutation operations (addEvent, removeInterval, setEventAtTime)
 * - Intervals are always maintained in sorted order by start time
 * - O(log n) lookups by start time, O(1) lookups by EntityId via hash map
 * 
 * ### View Storage (DigitalIntervalStorageType::View)
 * - **Zero-copy filtered view** of another series
 * - Created via createView() factory methods
 * - References source data via index vector; no data copying
 * - Supports filtering by time range or EntityId set
 * - **Read-only**: mutation operations will materialize to owning storage first
 * - Returns valid cache if view indices are contiguous
 * 
 * ### Lazy Storage (DigitalIntervalStorageType::Lazy)
 * - **On-demand computation** from transform views
 * - Created via createFromView() template method
 * - Stores a C++20 ranges view that computes interval elements on access
 * - Useful for transform pipelines without materializing intermediate results
 * - **Read-only**: mutation operations will materialize to owning storage first
 * - Always returns invalid cache (forces virtual dispatch)
 * 
 * ## TimeFrame Integration
 * 
 * Each interval's start/end is stored as a TimeFrameIndex, which is an index into the
 * series' associated TimeFrame. This enables:
 * - Different data sources to use different sampling rates
 * - Automatic time conversion when querying across timeframes
 * - Efficient range queries using binary search on indices
 * 
 * ## Entity Identity & Mutation Receipts
 * 
 * - **Container & element identity:** An embedded `ContainerIdentity` tracks the container's
 *   `EntityId` and 1-based `version()`. Default-constructed, copied, and Copy-on-Write view
 *   instances remain unbound (`containerId() == EntityId{0}`), incurring zero `EntityRegistry`
 *   locks. When bound to an `EntityRegistry`, mutating methods automatically mint, preserve, or
 *   tombstone per-interval `EntityId`s (for `IntervalLayout::Disjoint` merges, the earliest-start
 *   interval's `EntityId` is retained while absorbed intervals are tombstoned) and advance
 *   `version()` on real storage changes.
 * - **Zero-allocation splice, single-pass removal, & coalescing copy receipts:** Single-interval
 *   mutators (`addEvent`, `setEventAtTime`, `removeInterval`) return a stack-allocated
 *   `Neuralyzer::Entity::Lineage::SortedSpliceReceipt`, batch deletion
 *   (`deleteByEntityIdsWithReceipt`) returns a `Neuralyzer::Entity::Lineage::RemovalReceipt`, and
 *   subset copying (`copyByEntityIdsWithReceipt`) returns a
 *   `Neuralyzer::Entity::Lineage::CopyReceipt` encapsulating `IntervalLayout::Disjoint`
 *   `inherited_id` expansion and absorbed-interval tracking (`0` `materialize()` copies on View or
 *   Lazy sources). Callers recording provenance in `EntityRegistry` convert these receipts without
 *   snapshotting before/after container state.
 * - **Zero-copy owning spans:** `owningIntervalsSpan()` and `owningEntityIdsSpan()` expose
 *   read-only contiguous spans over `OwningDigitalIntervalStorage` (`{}` on View or Lazy storage)
 *   for zero-allocation batch tombstoning and in-place revision carry-forward.
 * 
 * @see DigitalIntervalStorage.hpp for storage implementation details
 * @see ClockTicksIntervalWithId for the element type returned by view()
 * @see IntervalWithId for index-based lazy-pipeline element type
 * @see TimeFrame for time base management
 * @see ContainerIdentity for intrinsic container identity and version tracking
 * @see EntityRegistry for session entity liveness and provenance storage
 * @see EntityMutationReceipts for the container mutation receipt contract (`SortedSpliceReceipt`, `RemovalReceipt`, `CopyReceipt`)
 * @note Owns sorted interval storage, Copy-on-Write views, per-interval `EntityId` slots, and
 *       structural splice receipts; semantic operation recipes, session provenance graphs, and
 *       cross-container orchestration reside in `EntityRegistry` and upper-tier callers.
 */

#include "DigitalTimeSeries/IntervalWithId.hpp"// IntervalWithId struct for element access
#include "Entity/ContainerIdentity.hpp"        // ContainerIdentity
#include "Entity/EntityTypes.hpp"              // EntityId
#include "Entity/Lineage/IndexMappings.hpp"    // SortedSpliceReceipt
#include "Observer/Observer_Data.hpp"          // ObserverData base class
#include "TimeFrame/TimeFrame.hpp"             // TimeFrame and TimeFrameIndex
#include "TimeFrame/interval_data.hpp"         // Interval struct
#include "TypeTraits/DataTypeTraits.hpp"
#include "storage/DigitalIntervalStorage.hpp"

#include <cassert>
#include <cstdint>
#include <memory>       // std::shared_ptr
#include <optional>     // std::optional
#include <ranges>       // std::ranges::views
#include <span>         // std::span
#include <string>       // std::string
#include <string_view>  // std::string_view
#include <unordered_set>// std::unordered_set
#include <utility>      // std::pair
#include <vector>       // std::vector


class EntityRegistry;
struct FreshContainerBindRequest;
struct FreshContainerBindResult;
template<typename T>
inline constexpr bool always_false_v = false;

/**
 * @brief Controls whether intervals in a series may overlap in time.
 *
 * - Disjoint: intervals are merged on insert via addEvent(); suitable for user annotations.
 * - Overlapping: intervals are inserted without merging; suitable for transform intermediates.
 *
 * Layout is fixed at construction and exposed via layout() only (no setter).
 *
 * Range-query behavior in storage backends depends on layout; see
 * @ref OwningDigitalIntervalStorage::assumeDisjointIntervals(),
 * @ref ViewDigitalIntervalStorage::filterByOverlappingRange(), and
 * @ref LazyDigitalIntervalStorage::getOverlappingRangeImpl().
 */
enum class IntervalLayout {
    Disjoint,   ///< Non-overlapping intervals; addEvent merges on insert
    Overlapping,///< Overlapping intervals allowed; addEvent does not merge
};

/**
 * @brief A sorted collection of time intervals with entity tracking
 * 
 * DigitalIntervalSeries stores intervals as (start, end, EntityId) tuples, maintaining
 * intervals in sorted order by start time. Each interval represents a time range
 * (compare to DigitalEventSeries for discrete time points).
 * 
 * ## Primary Interface
 * 
 * - **view()**: Returns a lazy range of ClockTicksIntervalWithId objects for iteration
 * - **getStoredInterval()**: Returns index-space interval at storage index (save/export)
 * - **viewInRange()**: Returns intervals overlapping a time range (requires TimeFrame)
 * - **hasIntervalAtTime()**: Check if any interval contains a time (requires TimeFrame)
 * - **addEvent()/removeInterval()**: Modify intervals (owning storage only)
 * - **createView()/createFromView()**: Create view/lazy backed series
 * - **materialize()**: Convert any storage type to owning storage
 * 
 * ## Storage Backends
 * 
 * The class supports three storage backends (Owning, View, Lazy) that provide
 * different performance tradeoffs. See @ref Digital_Interval_Series.hpp for details.
 * 
 * ## Example Usage
 * 
 * ```cpp
 * // Create and populate a series
 * DigitalIntervalSeries series;
 * series.setTimeFrame(my_time_frame);
 * series.addEvent(Interval{100, 200});
 * series.addEvent(Interval{300, 400});
 * 
 * // Iterate all intervals
 * for (auto interval : series.view()) {
 *     std::cout << "Interval [" << interval.interval.start 
 *               << ", " << interval.interval.end << "] with id " 
 *               << interval.entity_id.getValue() << "\n";
 * }
 * 
 * // Query range with timeframe
 * for (auto interval : series.viewInRange(start, end, source_timeframe)) {
 *     process(interval);
 * }
 * 
 * // Create filtered view
 * auto filtered = DigitalIntervalSeries::createView(
 *     std::make_shared<DigitalIntervalSeries>(series),
 *     50, 250);  // Intervals overlapping [50, 250]
 * ```
 * 
 * @note Intervals are always sorted by start time.
 * @note View and Lazy storage will auto-materialize on mutation.
 * 
 * @see ClockTicksIntervalWithId for view() element accessors (time(), id(), value())
 * @see DigitalEventSeries for discrete event data
 */
class DigitalIntervalSeries : public ObserverData {
public:
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<DigitalIntervalSeries, ClockTicksIntervalWithId> {
        static constexpr std::string_view type_name{"DigitalIntervalSeries"};
        static constexpr DM_DataType dm_data_type = DM_DataType::DigitalInterval;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = true;
    };

    // ========== Constructors ==========
    /**
     * @brief Default constructor
     * 
     * This constructor creates an empty DigitalIntervalSeries with owning storage.
     */
    DigitalIntervalSeries() = default;

    /**
     * @brief Constructor for DigitalIntervalSeries from a vector of intervals
     *
     * Creates a series with `IntervalLayout::Disjoint`. Intervals are sorted and any
     * overlapping or contiguous (`prev.end + 1 == curr.start`) intervals are coalesced,
     * matching the invariant enforced incrementally by @ref addEvent(). EntityIds are
     * initialized to 0.
     *
     * To preserve overlapping or adjacent intervals without coalescing, use
     * @ref createOverlapping().
     *
     * @param digital_vector Vector of intervals (will be sorted and coalesced)
     */
    explicit DigitalIntervalSeries(std::vector<TimeFrameInterval> digital_vector);

    /**
     * @brief Constructor from float pairs (legacy support)
     *
     * Creates a series with `IntervalLayout::Disjoint`, sorting and coalescing any
     * overlapping or contiguous intervals identically to @ref addEvent().
     *
     * @param digital_vector Vector of (start, end) pairs as floats
     */
    explicit DigitalIntervalSeries(std::vector<std::pair<float, float>> const & digital_vector);

    // =============================================================
    // ==================== RANGES INTERFACE =======================
    // =============================================================

    /**
     * @brief Get a std::ranges compatible view of the series in absolute clock-tick time.
     *
     * Returns a random-access view that synthesizes ClockTicksIntervalWithId objects on demand.
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     * @see getStoredInterval for index-space access (save/export)
     */
    [[nodiscard]] auto view() const {
        assert(_time_frame != nullptr && "view() requires series time frame");
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(size_t{0}, size()) | std::views::transform([this, time_frame](size_t idx) {
                   return ClockTicksIntervalWithId(
                           toClockTicksInterval(_storage.getInterval(idx), *time_frame),
                           _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get the stored interval at a flat storage index in TimeFrameIndex space.
     *
     * Use for save/export and other persistence paths that must write index coordinates.
     *
     * @param index Flat index in [0, size())
     * @return TimeFrameInterval from internal storage
     */
    [[nodiscard]] TimeFrameInterval getStoredInterval(size_t index) const {
        return _storage.getInterval(index);
    }

    /**
     * @brief Return the half-open index range `[lo, hi)` of stored intervals overlapping `[start, end]`.
     *
     * Operates directly in the series' internal `TimeFrameIndex` space without requiring an
     * attached `TimeFrame`. Uses $O(\log n)$ binary search on disjoint series (`0` extra memory)
     * and $O(\log n)$ `prefix_max_end` binary search on overlapping series.
     *
     * @note For `IntervalLayout::Overlapping`, `[lo, hi)` is the tight bounding index range
     *       `[first_overlapping, last_overlapping + 1)`; interior indices `i` in `(lo, hi - 1)`
     *       may end before @p start if enclosed by an earlier wider interval.
     */
    [[nodiscard]] std::pair<size_t, size_t> getStoredOverlappingRange(
            TimeFrameIndex start,
            TimeFrameIndex end) const {
        return _storage.getOverlappingRange(start, end);
    }

    /**
     * @brief Get the stored EntityId at a flat storage index.
     *
     * @param index Flat index in [0, size())
     * @return EntityId from internal storage
     */
    [[nodiscard]] EntityId getStoredEntityId(size_t index) const {
        return _storage.getEntityId(index);
    }

    /**
     * @brief Get intervals in a time range as a lazy view of IntervalWithId objects
     * 
     * This is the primary range query interface. It requires a source TimeFrame
     * parameter to enable proper time conversion when the query time base differs
     * from the series' internal time base.
     * 
     * Returns intervals that overlap with the given range [start_index, stop_index].
     * 
     * @param start_index Start time index (inclusive)
     * @param stop_index Stop time index (inclusive)
     * @param source_time_frame The time frame that start_index/stop_index are expressed in
     * @return Lazy view of ClockTicksIntervalWithId objects overlapping the range
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     * @perf_role DigitalIntervalSeries::steady_query
     * @perf_time NlgN
     * @perf_alloc zero
     */
    [[nodiscard]] auto viewInRange(TimeFrameIndex start_index,
                                   TimeFrameIndex stop_index,
                                   TimeFrame const & source_time_frame) const {
        assert(_time_frame != nullptr && "viewInRange requires series time frame");
        auto const time_range = _getConvertedTimeRange(start_index, stop_index, source_time_frame);
        TimeFrame const * time_frame = _time_frame.get();
        auto const [lo, hi] = _storage.getOverlappingRange(time_range.first, time_range.second);
        return std::views::iota(lo, hi) |
               std::views::transform([this, time_frame](size_t idx) {
                   return ClockTicksIntervalWithId(
                           toClockTicksInterval(_storage.getInterval(idx), *time_frame),
                           _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get overlapping intervals within an inclusive physical `ClockTicksInterval` as a lazy view.
     *
     * Resolves @p interval against `_time_frame` to the exact inclusive range of frames whose
     * timestamps lie inside `[interval.start, interval.end]` (1:1 fallback when `_time_frame == nullptr`,
     * empty view on inverted intervals, empty clocks, or out-of-range bounds).
     */
    [[nodiscard]] auto viewInRange(ClockTicksInterval const & interval) const {
        std::pair<size_t, size_t> range{0U, 0U};
        if (auto const resolved = _resolveClockTicksRange(interval); resolved.has_value()) {
            range = _storage.getOverlappingRange(resolved->start, resolved->end);
        }
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(range.first, range.second) |
               std::views::transform([this, time_frame](size_t idx) {
                   TimeFrameInterval const stored = _storage.getInterval(idx);
                   ClockTicksInterval const ticks_iv =
                           time_frame != nullptr
                                   ? toClockTicksInterval(stored, *time_frame)
                                   : ClockTicksInterval{ClockTicks{stored.start.getValue()},
                                                        ClockTicks{stored.end.getValue()}};
                   return ClockTicksIntervalWithId(ticks_iv, _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get overlapping intervals within inclusive physical `[start, end]` bounds as a lazy view.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] auto viewInRange(ClockTicks start, ClockTicks end) const {
        return viewInRange(ClockTicksInterval{start, end});
    }

    /**
     * @brief Get overlapping intervals in a range as a lazy view of clock-tick intervals.
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     *
     * @param start_index Start time index (inclusive)
     * @param stop_index Stop time index (inclusive)
     * @param source_time_frame The time frame that start_index/stop_index are expressed in
     * @return Lazy view of ClockTicksInterval values overlapping the range
     */
    [[nodiscard]] auto viewIntervalsInRange(TimeFrameIndex start_index,
                                            TimeFrameIndex stop_index,
                                            TimeFrame const & source_time_frame) const {
        assert(_time_frame != nullptr && "viewIntervalsInRange requires series time frame");
        auto const time_range = _getConvertedTimeRange(start_index, stop_index, source_time_frame);
        TimeFrame const * time_frame = _time_frame.get();
        auto const [lo, hi] = _storage.getOverlappingRange(time_range.first, time_range.second);
        return std::views::iota(lo, hi) |
               std::views::transform([this, time_frame](size_t idx) {
                   return toClockTicksInterval(_storage.getInterval(idx), *time_frame);
               });
    }

    /**
     * @brief Check if any interval contains the specified time
     * 
     * @param time The time index to check
     * @param source_time_frame The time frame that the time index is expressed in
     * @return true if any interval contains the time, false otherwise
     */
    [[nodiscard]] bool hasIntervalAtTime(TimeFrameIndex time, TimeFrame const & source_time_frame) const {
        auto converted_time = _getConvertedTime(time, source_time_frame);
        return _hasIntervalAtTime(converted_time);
    }

    /**
     * @brief Check if any interval contains the specified physical `ClockTicks` timestamp.
     *
     * Resolves @p time against `_time_frame` under @p mode (falling back 1:1 when unbound);
     * returns `false` if resolution yields `std::nullopt` (empty clock or `ClockLookupMode::Exact` miss).
     */
    [[nodiscard]] bool hasIntervalAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const {
        auto const resolved = _resolveClockTicks(time, mode);
        return resolved.has_value() && _hasIntervalAtTime(*resolved);
    }

    // ========== Setters ==========

    /**
     * @brief Add a new interval to the series in sorted order (coalescing overlaps in Disjoint layout).
     *
     * Returns a zero-allocation stack @ref Neuralyzer::Entity::Lineage::SortedSpliceReceipt describing
     * the exact contiguous flat-index splice (`changed == false` on duplicate/contained no-ops).
     *
     * @perf_role DigitalIntervalSeries::monotonic_append
     * @perf_time NlgN
     * @perf_alloc linear_bytes
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(TimeFrameInterval new_interval);

    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(TimeFrameIndex start, TimeFrameIndex end);

    /**
     * @brief Add a new interval specified in physical `ClockTicksInterval` coordinates.
     *
     * Resolves both endpoints against `_time_frame` under @p mode (falling back 1:1 when unbound).
     * Returns a no-op receipt (`changed == false`) without mutating storage if `interval.start > interval.end`
     * or if either endpoint resolves to `std::nullopt`.
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(
            ClockTicksInterval new_interval,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Add a new interval specified by physical `[start, end]` `ClockTicks` endpoints.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt addEvent(
            ClockTicks start,
            ClockTicks end,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Set or clear single-frame interval coverage on a Disjoint series.
     *
     * @return Zero-allocation @ref Neuralyzer::Entity::Lineage::SortedSpliceReceipt capturing
     *         insert, extend/trim (`1 -> 1`), bridge merge (`2 -> 1`), interior split (`1 -> 2`),
     *         or 1-frame delete (`1 -> 0`).
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt setEventAtTime(TimeFrameIndex time, bool event);

    /**
     * @brief Set or clear single-frame interval coverage at a physical `ClockTicks` timestamp.
     *
     * Returns a no-op receipt (`changed == false`) without mutating storage if resolving @p time
     * under @p mode yields `std::nullopt`.
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt setEventAtTime(
            ClockTicks time,
            bool event,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Remove an exact-match interval from the series.
     *
     * @param interval The interval to remove
     * @return @ref Neuralyzer::Entity::Lineage::SortedSpliceReceipt (`static_cast<bool>(receipt)` is
     *         `true` if the interval was found and removed, `false` otherwise)
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt removeInterval(TimeFrameInterval const & interval);

    /**
     * @brief Remove an interval specified in physical `ClockTicksInterval` coordinates.
     *
     * Returns a no-op receipt (`changed == false`) if endpoint resolution yields `std::nullopt`
     * or no stored interval matches the resolved bounds.
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt removeInterval(
            ClockTicksInterval const & interval,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Remove multiple intervals from the series
     * 
     * @param intervals The intervals to remove
     * @return The number of intervals that were successfully removed
     */
    size_t removeIntervals(std::vector<TimeFrameInterval> const & intervals);

    /**
     * @brief Remove multiple intervals specified in physical `ClockTicksInterval` coordinates.
     *
     * Intervals whose endpoints fail to resolve under @p mode are skipped without error.
     */
    size_t removeIntervals(
            std::vector<ClockTicksInterval> const & intervals,
            ClockLookupMode mode = ClockLookupMode::Nearest);

    template<typename T, typename B>
    void setEventsAtTimes(std::vector<T> times, std::vector<B> events) {
        bool changed = false;
        for (size_t i = 0; i < times.size(); ++i) {
            if (_setEventAtTimeInternal(TimeFrameIndex(times[i]), events[i])) {
                changed = true;
            }
        }
        if (changed) {
            _identity.bumpVersion();
        }
        _cacheOptimizationPointers();
        notifyObservers();
    }

    // ========== Entity-Based Bulk Operations ==========

    /**
     * @brief Copy intervals with specific EntityIds to another DigitalIntervalSeries
     *
     * Copies all intervals matching the given EntityIds to the target series.
     * Copied intervals receive fresh EntityIds in the target when the target is bound
     * to an EntityRegistry (via addEvent).
     *
     * @note When the target layout is Disjoint, addEvent merges overlapping intervals and
     *       the number of intervals added may be fewer than the number of EntityIds matched.
     *
     * @param target The target series to copy intervals to
     * @param entity_ids Set of EntityIds to copy
     * @param notify If Yes, the target notifies observers after the operation
     * @return The number of intervals actually copied (before any merging)
     */
    std::size_t copyByEntityIds(DigitalIntervalSeries & target,
                                std::unordered_set<EntityId> const & entity_ids,
                                NotifyObservers notify);

    /**
     * @brief Copy intervals matching @p entity_ids (directly from Owning, View, or Lazy storage
     *        without materializing temporary containers) into @p target and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::CopyReceipt (`0` heap allocations on no-op).
     *
     * Encapsulates `IntervalLayout::Disjoint` `inherited_id` expansion and multi-interval
     * coalescing without snapshotting the entire destination container.
     *
     * @param src_time_frame Optional source clock for cross-clock interval bound conversion
     * @param dst_time_frame Optional destination clock for cross-clock interval bound conversion
     * @param out_minted_or_expanded_dst_ids Optional set cleared and populated with minted or expanded `EntityId`s in @p target
     * @param out_absorbed_dst_intervals Optional vector cleared and populated with pre-copy @p target intervals absorbed/expanded by `Disjoint` merges
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DigitalIntervalSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            TimeFrame const * src_time_frame = nullptr,
            TimeFrame const * dst_time_frame = nullptr,
            std::unordered_set<EntityId> * out_minted_or_expanded_dst_ids = nullptr,
            std::vector<TimeFrameInterval> * out_absorbed_dst_intervals = nullptr) const;

    /**
     * @brief Delete intervals matching specific EntityIds from this series
     *
     * Removes matching intervals in O(N), tombstones their EntityIds in a single batch,
     * compacts surviving same-start ordinals (for Overlapping layouts), bumps version(),
     * and notifies observers when requested.
     *
     * @param entity_ids Set of EntityIds to delete
     * @param notify If Yes, observers are notified after a non-empty deletion
     * @return Number of intervals actually deleted
     */
    std::size_t deleteByEntityIds(std::unordered_set<EntityId> const & entity_ids,
                                  NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Delete intervals matching @p entity_ids in a single $O(N)$ pass and return a
     *        @ref Neuralyzer::Entity::Lineage::RemovalReceipt (`0` heap allocations on no-op).
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::RemovalReceipt
    deleteByEntityIdsWithReceipt(std::unordered_set<EntityId> const & entity_ids,
                                 NotifyObservers notify = NotifyObservers::Yes);

    // NOTE: moveByEntityIds is intentionally NOT implemented for DigitalIntervalSeries.
    //
    // Moving intervals between series has unresolved edge cases due to interval merging:
    //   - Disjoint-layout series merge overlapping intervals on insert.
    //   - If a moved interval overlaps with an existing interval in the target, the two
    //     will be merged into a single new interval.
    //   - The original EntityId of the moved interval is lost during merging, but any
    //     group memberships tied to that EntityId are NOT automatically cleaned up.
    //   - The merged interval in the target gets a new EntityId that is not associated
    //     with any group, leaving group state inconsistent.
    //   - Similarly, removing the source interval may orphan group references.
    //
    // A proper implementation would need to define merging semantics for EntityIds and
    // group memberships. Until those semantics are decided, move operations should be
    // done manually at the UI level where the user can handle conflicts.

    // ========== Getters ==========

    [[nodiscard]] size_t size() const { return _storage.size(); }

    /**
     * @brief Get the interval layout fixed at construction.
     * @return IntervalLayout::Disjoint (default) or IntervalLayout::Overlapping
     */
    [[nodiscard]] IntervalLayout layout() const noexcept { return _layout; }

    // ========== Range-Mode Interval Queries ==========

    /**
     * @brief Controls how intervals at range boundaries are handled
     */
    enum class RangeMode {
        CONTAINED,  ///< Only intervals fully contained within range
        OVERLAPPING,///< Any interval that overlaps with range
        CLIP        ///< Clip intervals at range boundaries
    };

    /**
     * @brief Get intervals in a time range with TimeFrame conversion
     *
     * @deprecated For OVERLAPPING mode, prefer viewInRange() or viewIntervalsInRange()
     *             which provide lazy evaluation.
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     *
     * @tparam mode RangeMode::CONTAINED (default), OVERLAPPING, or CLIP
     * @param start_time Start time index in source_timeframe
     * @param stop_time Stop time index in source_timeframe
     * @param source_timeframe TimeFrame the indices are expressed in
     * @return Lazy view of ClockTicksInterval objects (or vector for CLIP mode)
     * @see viewIntervalsInRange for preferred alternative
     */
    template<RangeMode mode = RangeMode::CONTAINED>
    auto getIntervalsInRange(
            TimeFrameIndex start_time,
            TimeFrameIndex stop_time,
            TimeFrame const & source_timeframe) const {
        assert(_time_frame != nullptr && "getIntervalsInRange requires series time frame");

        TimeFrameIndex query_start = start_time;
        TimeFrameIndex query_stop = stop_time;
        if (&source_timeframe != _time_frame.get()) {
            auto converted = convertTimeFrameRange(start_time,
                                                   stop_time,
                                                   source_timeframe,
                                                   *_time_frame);
            query_start = converted.first;
            query_stop = converted.second;
        }

        if constexpr (mode == RangeMode::CLIP) {
            return _getClockTicksIntervalsClipped(query_start, query_stop);
        } else {
            return _getIntervalsInRangeLazy<mode>(query_start, query_stop);
        }
    }

    // ========== Time Frame ==========

    /**
     * @brief Set the time frame
     * 
     * @param time_frame The time frame to set
     */
    void setTimeFrame(std::shared_ptr<TimeFrame> time_frame) { _time_frame = std::move(time_frame); }

    /**
     * @brief Get the time frame
     * 
     * @return The time frame (may be nullptr)
     */
    [[nodiscard]] std::shared_ptr<TimeFrame> getTimeFrame() const { return _time_frame; }

    // ===== Identity =====
    void setIdentityContext(std::string const & data_key, EntityRegistry * registry);

    void bindContainerIdentity(std::shared_ptr<EntityRegistry> const & registry,
                               EntityId container_id,
                               std::uint32_t synced_version = 0U) noexcept;

    [[nodiscard]] FreshContainerBindResult tryBindFreshContainer(
            std::shared_ptr<EntityRegistry> const & registry,
            FreshContainerBindRequest const & request);

    void assignRevisionEntityIds(std::shared_ptr<EntityRegistry> const & registry,
                                 EntityId container_id,
                                 std::uint32_t synced_version,
                                 std::vector<EntityId> assigned_ids);

    /**
     * @brief Read-only contiguous span of sorted `TimeFrameInterval` values when backed by
     *        `OwningDigitalIntervalStorage` (empty span on View or Lazy storage).
     */
    [[nodiscard]] std::span<TimeFrameInterval const> owningIntervalsSpan() const noexcept;

    /**
     * @brief Read-only contiguous span of owned `IntervalEntity` IDs when backed by
     *        `OwningDigitalIntervalStorage` (empty span on View or Lazy storage).
     */
    [[nodiscard]] std::span<EntityId const> owningEntityIdsSpan() const noexcept;

    EntityId bindAndRebuildEntityIds(std::string_view data_key,
                                     std::shared_ptr<EntityRegistry> const & registry,
                                     EntityId clock_entity_id);

    [[nodiscard]] EntityId bindDetachedPreview(
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId clock_entity_id = EntityId{0});

    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    void rebuildAllEntityIds();

    // ========== Entity Lookup Methods ==========

    /**
     * @brief Resolve a non-zero @p entity_id to its internal stored `TimeFrameInterval` (`[start, end]` indices).
     *
     * Operates in $O(1)$ (`0` locks, `0` hash allocations) via @ref LazyEntityIdIndex Tier 1
     * on contiguous owning/view series and lazy Tier 2 flat hashing after out-of-order edits,
     * without requiring an attached `TimeFrame`.
     *
     * @param entity_id IntervalEntity ID to look up
     * @return Stored `TimeFrameInterval`, or `std::nullopt` if sentinel `EntityId{0}` or absent
     */
    [[nodiscard]] std::optional<TimeFrameInterval> findStoredIntervalByEntityId(EntityId entity_id) const;

    /**
     * @brief Resolve a non-zero @p entity_id to its internal stored interval start `TimeFrameIndex`.
     *
     * @param entity_id IntervalEntity ID to look up
     * @return Stored start `TimeFrameIndex`, or `std::nullopt` if sentinel `EntityId{0}` or absent
     * @see getIntervalByEntityId for physical `ClockTicksInterval` resolution
     */
    [[nodiscard]] std::optional<TimeFrameIndex> findStartTimeByEntityId(EntityId entity_id) const;

    /**
     * @brief Find the interval data associated with a specific EntityId.
     * 
     * This method provides reverse lookup from EntityId to the actual interval data,
     * supporting group-based visualization workflows.
     * 
     * @param entity_id The EntityId to look up
     * @return Optional containing the interval data if found, std::nullopt otherwise
     */
    [[nodiscard]] std::optional<ClockTicksInterval> getIntervalByEntityId(EntityId entity_id) const;

    /**
     * @brief Get all intervals that match the given EntityIds.
     * 
     * This method is optimized for batch lookup of multiple EntityIds,
     * useful for group-based operations.
     * 
     * @param entity_ids Vector of EntityIds to look up
     * @return Vector of pairs containing {EntityId, Interval} for found entities
     */
    [[nodiscard]] std::vector<std::pair<EntityId, ClockTicksInterval>> getIntervalsByEntityIds(std::vector<EntityId> const & entity_ids) const;

    // ========== Storage Type Queries ==========

    /**
     * @brief Check if this series uses view storage (doesn't own data)
     * @return true if storage is a view, false otherwise
     */
    [[nodiscard]] bool isView() const { return _storage.isView(); }

    /**
     * @brief Check if this series uses lazy storage
     * @return true if storage is lazy-evaluated, false otherwise
     */
    [[nodiscard]] bool isLazy() const { return _storage.isLazy(); }

    /**
     * @brief Get the storage type of this series
     * @return The storage type enum value
     */
    [[nodiscard]] DigitalIntervalStorageType getStorageType() const { return _storage.getStorageType(); }

    // ========== Factory Methods ==========

    /**
     * @brief Create a series that preserves overlapping intervals on insert.
     *
     * Intervals are sorted and stored without merging. Intended for transform
     * pipeline intermediates rather than interactive annotation.
     *
     * @param intervals Initial intervals (sorted during construction)
     * @param time_frame Optional time frame for the series
     * @return Shared pointer to new owning series with Overlapping layout
     */
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createOverlapping(
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame = nullptr);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by overlapping time range [start, end].
     *
     * Returns a new DigitalIntervalSeries that references @p source's data without copying.
     * The view includes intervals overlapping with [start, end].
     *
     * @param source Source series to create view from (owning, view, or lazy).
     * @param start Start time (inclusive).
     * @param end End time (inclusive).
     * @return Shared pointer to new view-based series.
     *
     * @post The returned view observes an immutable snapshot of @p source at creation time.
     *       Subsequent mutations to @p source detach via Copy-on-Write and never alter, shift,
     *       or invalidate live views.
     * @post If @p source is already a view, the result strictly intersects with @p source's
     *       active subset and flattens to depth 1 (O(1) for disjoint contiguous range views).
     * @note Views register zero ObserverData callbacks; widgets observe @p source once and
     *       re-create views (or check @ref version()) when notified.
     * @note Thread-safety: once createView() returns, the returned view may be read on another
     *       thread concurrently with later mutations on @p source. Calling createView()
     *       concurrently with a mutation on the same @p source is undefined behavior.
     * @note Mutating a view-backed DigitalIntervalSeries directly via addEvent()/removeInterval()/
     *       setEventAtTime() materializes it into an independent owning copy without modifying @p source.
     * @perf_role DigitalIntervalSeries::zero_copy_view
     * @perf_time (1)
     * @perf_alloc max_bytes=4096
     */
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            TimeFrameIndex start,
            TimeFrameIndex end);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by inclusive physical `ClockTicksInterval`.
     *
     * Resolves @p interval against @p source's `TimeFrame` to the exact inclusive range of frames
     * whose timestamps lie inside `[interval.start, interval.end]` (1:1 fallback when unbound).
     * Returns `nullptr` if @p source is `nullptr`, or an empty view preserving layout and `TimeFrame`
     * when no frames fall in range.
     */
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            ClockTicksInterval const & interval);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by inclusive physical `[start, end]` bounds.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            ClockTicks start,
            ClockTicks end);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by EntityIds.
     *
     * @param source Source series to create view from (owning, view, or lazy).
     * @param entity_ids Set of EntityIds to include in the view.
     * @return Shared pointer to new view-based series.
     *
     * @post The returned view observes an immutable snapshot of @p source at creation time.
     *       If @p source is already a view, the result strictly intersects with @p source's
     *       active subset and flattens to depth 1.
     * @note Thread-safety: same handoff guarantee as the time-range createView() overload.
     */
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createView(
            std::shared_ptr<DigitalIntervalSeries const> const & source,
            std::unordered_set<EntityId> const & entity_ids);

    /**
     * @brief Create an O(1) immutable CoW snapshot covering all intervals in @p source.
     *
     * - If @p source is null, returns nullptr.
     * - If @p source is already a view, returns @p source directly (O(1), 0 allocations).
     * - If @p source is owning, wraps its shared storage in a full-range contiguous view (~200 B, 0 copies).
     * - If @p source is lazy, materializes an independent snapshot preserving layout, TimeFrame, and EntityIds.
     *
     * @param source Source series to snapshot.
     * @return Immutable CoW snapshot containing the same intervals, EntityIds, and TimeFrame as @p source.
     * @post Subsequent mutations on @p source never modify, shift, or invalidate the returned snapshot.
     */
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries const> createFullView(
            std::shared_ptr<DigitalIntervalSeries const> const & source);

    /**
     * @brief Materialize this series into a new owning series
     * 
     * If this series uses view or lazy storage, creates a new series
     * with owning storage containing copies of all data.
     * 
     * @return Shared pointer to new owning series
     */
    [[nodiscard]] std::shared_ptr<DigitalIntervalSeries> materialize() const;

    /**
     * @brief Create a lazy-evaluated series from a transform view
     * 
     * Creates a new DigitalIntervalSeries backed by lazy storage that computes
     * elements on-demand from the provided view. Useful for transform pipelines
     * where you want to defer computation until elements are accessed.
     * 
     * The view must yield objects with .interval and .entity_id members (ClockTicksIntervalWithId
     * or IntervalWithId), or be a pair/tuple of (Interval, EntityId).
     *
     * @tparam ViewType Random-access range type yielding interval-with-id-like objects
     * @param view The transform view (will be moved)
     * @param num_elements Number of elements in the view
     * @param time_frame Optional time frame for the new series
     * @return New series backed by lazy storage
     * 
     * @note The resulting series is read-only. Call materialize() to convert
     *       to an owning series if you need to modify the data.
     * 
     * @example
     * @code
     * auto source = std::make_shared<DigitalIntervalSeries>(...);
     * 
     * // Create a lazy transform that shifts all intervals by 100
     * auto shifted_view = source->view()
     *     | std::views::transform([](ClockTicksIntervalWithId const& iwid) {
     *           return ClockTicksIntervalWithId(
     *               ClockTicksInterval{iwid.interval.start + 100, iwid.interval.end + 100},
     *               iwid.entity_id);
     *       });
     * 
     * auto lazy_series = DigitalIntervalSeries::createFromView(
     *     shifted_view, source->size(), source->getTimeFrame());
     * @endcode
     */
    template<typename ViewType>
    [[nodiscard]] static std::shared_ptr<DigitalIntervalSeries> createFromView(
            ViewType view,
            size_t num_elements,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            IntervalLayout layout = IntervalLayout::Overlapping);

    /**
     * @brief Get the storage cache for fast-path iteration
     * 
     * Returns a cache structure with pointers to contiguous data if available.
     * 
     * @return DigitalIntervalStorageCache with valid pointers if contiguous
     */
    [[nodiscard]] DigitalIntervalStorageCache getStorageCache() const { return _storage.tryGetCache(); }

    /**
     * @brief Monotonically increasing 1-based revision counter incremented on every mutation of this series.
     *
     * @note Starts at 1 (`0` is reserved for invalid/uninitialized version slots). Unchanged by
     *       no-op mutations (e.g., removing a non-existent interval or adding an interval already
     *       contained in an existing disjoint interval). Views do not inherit a live version link;
     *       compare against a cached version to detect staleness in O(1).
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

private:
    DigitalIntervalStorageWrapper _storage;
    DigitalIntervalStorageCache _cached_storage;// Fast-path cache
    std::shared_ptr<TimeFrame> _time_frame{nullptr};
    IntervalLayout _layout{IntervalLayout::Disjoint};
    ContainerIdentity _identity{};

    // Cache management
    void _cacheOptimizationPointers();
    void _assertCacheCoherent() const;

    /**
     * @brief Sync owning storage disjoint-interval hint for range-query fast paths.
     *
     * Maps `IntervalLayout::Disjoint` to `OwningDigitalIntervalStorage::setAssumeDisjointIntervals(true)`
     * and `IntervalLayout::Overlapping` to `false`. View storage reads the source hint via
     * @ref ViewDigitalIntervalStorage::filterByOverlappingRange().
     *
     * @see OwningDigitalIntervalStorage::setAssumeDisjointIntervals()
     * @see OwningDigitalIntervalStorage::getOverlappingRangeImpl()
     */
    void _syncStorageDisjointHint();

    /**
     * @brief Ensure this series has exclusive mutable owning storage (materializing views/lazy first).
     */
    OwningDigitalIntervalStorage * _ensureMutableOwning();

    /**
     * @brief Core mutation logic for adding/merging intervals.
     * @return Zero-allocation @ref Neuralyzer::Entity::Lineage::SortedSpliceReceipt (`changed == false`
     *         when the new interval was duplicate or fully contained in an existing disjoint interval).
     */
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt _addEventInternal(TimeFrameInterval new_interval);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt _setEventAtTimeInternal(TimeFrameIndex time, bool event);
    Neuralyzer::Entity::Lineage::SortedSpliceReceipt _removeEventAtTimeInternal(TimeFrameIndex time);
    Neuralyzer::Entity::Lineage::RemovalReceipt _deleteByEntityIdsImpl(
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            bool build_receipt);
    std::pair<std::size_t, Neuralyzer::Entity::Lineage::CopyReceipt> _copyByEntityIdsImpl(
            DigitalIntervalSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            TimeFrame const * src_time_frame,
            TimeFrame const * dst_time_frame,
            bool build_receipt,
            std::unordered_set<EntityId> * out_minted_or_expanded_dst_ids,
            std::vector<TimeFrameInterval> * out_absorbed_dst_intervals) const;

    /**
     * @brief Lazy range of clock-tick intervals for CONTAINED or OVERLAPPING queries.
     *
     * @pre @ref getTimeFrame() must be non-null
     * @tparam mode RangeMode::CONTAINED or RangeMode::OVERLAPPING
     */
    template<RangeMode mode>
    auto _getIntervalsInRangeLazy(
            TimeFrameIndex start_time,
            TimeFrameIndex stop_time) const {
        static_assert(mode == RangeMode::CONTAINED || mode == RangeMode::OVERLAPPING,
                      "_getIntervalsInRangeLazy supports CONTAINED and OVERLAPPING only");

        TimeFrame const * time_frame = _time_frame.get();
        assert(time_frame != nullptr && "_getIntervalsInRangeLazy requires series time frame");

        auto const [lo, hi] = (mode == RangeMode::OVERLAPPING)
                                      ? _storage.getOverlappingRange(start_time, stop_time)
                                      : _storage.getContainedRange(start_time, stop_time);

        return std::views::iota(lo, hi) |
               std::views::transform([this, time_frame](size_t idx) {
                   return toClockTicksInterval(_storage.getInterval(idx), *time_frame);
               });
    }

    /**
     * @brief Materialized clipped intervals in clock-tick space.
     *
     * @pre @ref getTimeFrame() must be non-null
     */
    [[nodiscard]] std::vector<ClockTicksInterval> _getClockTicksIntervalsClipped(
            TimeFrameIndex start_time,
            TimeFrameIndex stop_time) const;

    // Helper method to handle clipping intervals at range boundaries
    std::vector<TimeFrameInterval> _getIntervalsAsVectorClipped(
            TimeFrameIndex start_time,
            TimeFrameIndex stop_time) const {

        std::vector<TimeFrameInterval> result;

        auto const [lo, hi] = _storage.getOverlappingRange(start_time, stop_time);
        for (size_t i = lo; i < hi; ++i) {
            TimeFrameInterval const interval = _storage.getInterval(i);

            // Skip interior non-overlapping holes in IntervalLayout::Overlapping
            if (interval.end < start_time || interval.start > stop_time)
                continue;

            // Create a new clipped interval based on original interval values
            // but clipped at the transformed boundaries
            TimeFrameIndex clipped_start = interval.start;
            if (clipped_start < start_time) {
                // Binary search or interpolation to find the original value
                // that transforms to start_time would be ideal here
                // For now, use a simple approach:
                while (clipped_start < start_time && clipped_start < interval.end)
                    clipped_start++;
            }

            TimeFrameIndex clipped_end = interval.end;
            if (clipped_end > stop_time) {
                while (clipped_end > interval.start && clipped_end > stop_time)
                    clipped_end = clipped_end - TimeFrameIndex{1};
            }

            result.push_back(TimeFrameInterval{clipped_start, clipped_end});
        }

        return result;
    }

    /**
     * @brief Get time values from TimeFrameIndex range
     * 
     * @param start_index Start time index
     * @param stop_index Stop time index
     * @return std::pair<ClockTicks, ClockTicks> Start and stop time values
     * 
     * @throw std::runtime_error if no time frame is set
     */
    [[nodiscard]] std::pair<ClockTicks, ClockTicks> _getTimeRangeFromIndices(
            TimeFrameIndex start_index,
            TimeFrameIndex stop_index) const;

    // ========== Private Range Query Helpers ==========

    /**
     * @brief Resolve a physical `ClockTicks` timestamp into this series' storage `TimeFrameIndex`.
     *
     * Falls back 1:1 to `TimeFrameIndex{time.getValue()}` when unbound (`_time_frame == nullptr`).
     */
    [[nodiscard]] std::optional<TimeFrameIndex> _resolveClockTicks(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    /**
     * @brief Resolve an inclusive physical `ClockTicksInterval` to the exact inclusive range of
     *        storage `TimeFrameIndex` frames whose clock timestamps lie within `[start, end]`.
     *
     * Returns `std::nullopt` when `interval.start > interval.end`, when `_time_frame` is empty,
     * or when no frame timestamp in `_time_frame` falls inside `[interval.start, interval.end]`.
     */
    [[nodiscard]] std::optional<TimeFrameInterval> _resolveClockTicksRange(
            ClockTicksInterval const & interval) const;

    /**
     * @brief Resolve both endpoints of a `ClockTicksInterval` under @p mode for mutations.
     *
     * Returns `std::nullopt` if `interval.start > interval.end`, if either endpoint fails to
     * resolve under @p mode, or if the resolved start exceeds the resolved end.
     */
    [[nodiscard]] std::optional<TimeFrameInterval> _resolveClockTicksIntervalEndpoints(
            ClockTicksInterval const & interval,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    /**
     * @brief Convert time range from source time frame to internal time values
     * 
     * @param start_index Start time index in source_time_frame
     * @param stop_index Stop time index in source_time_frame
     * @param source_time_frame The time frame the indices are expressed in
     * @return Pair of (start_time, stop_time) as TimeFrameIndex values for internal use
     */
    [[nodiscard]] std::pair<TimeFrameIndex, TimeFrameIndex> _getConvertedTimeRange(
            TimeFrameIndex start_index,
            TimeFrameIndex stop_index,
            TimeFrame const & source_time_frame) const {
        // Fast path: same time frame or no conversion needed
        if (&source_time_frame == _time_frame.get() || !_time_frame.get()) {
            return {start_index, stop_index};
        }
        // Convert to our time frame
        auto [target_start, target_stop] = convertTimeFrameRange(
                start_index, stop_index, source_time_frame, *_time_frame);
        return {target_start, target_stop};
    }

    /**
     * @brief Convert a single time index from source time frame to internal time value
     * 
     * @param time_index Time index in source_time_frame
     * @param source_time_frame The time frame the index is expressed in
     * @return int64_t time value for internal use
     */
    [[nodiscard]] TimeFrameIndex _getConvertedTime(
            TimeFrameIndex time_index,
            TimeFrame const & source_time_frame) const {
        if (&source_time_frame == _time_frame.get() || !_time_frame.get()) {
            return time_index;
        }
        // Convert using the same logic as range conversion
        auto [target, _] = convertTimeFrameRange(
                time_index, time_index, source_time_frame, *_time_frame);
        return target;
    }

    /**
     * @brief Internal implementation of hasIntervalAtTime without TimeFrame conversion
     * 
     * @param time The time value to check (already in internal coordinates)
     * @return true if any interval contains the time
     */
    [[nodiscard]] bool _hasIntervalAtTime(TimeFrameIndex time) const {
        return _storage.hasIntervalAtTime(time);
    }
};

// =============================================================================
// Template Implementation
// =============================================================================

template<typename ViewType>
std::shared_ptr<DigitalIntervalSeries> DigitalIntervalSeries::createFromView(
        ViewType view,
        size_t num_elements,
        std::shared_ptr<TimeFrame> time_frame,
        IntervalLayout layout) {
    auto result = std::make_shared<DigitalIntervalSeries>();
    result->_layout = layout;
    result->_time_frame = time_frame;
    result->_storage = DigitalIntervalStorageWrapper{
            LazyDigitalIntervalStorage<ViewType>{std::move(view), num_elements, time_frame}};
    result->_cacheOptimizationPointers();
    return result;
}

#endif// DIGITAL_INTERVAL_SERIES_HPP

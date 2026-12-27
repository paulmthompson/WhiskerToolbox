#ifndef BEHAVIORTOOLBOX_DIGITAL_EVENT_SERIES_HPP
#define BEHAVIORTOOLBOX_DIGITAL_EVENT_SERIES_HPP

/**
 * @file Digital_Event_Series.hpp
 * @brief DigitalEventSeries class for managing time-stamped discrete events
 * 
 * This file provides the DigitalEventSeries class, which represents a sorted collection
 * of discrete events, where each event is defined by a TimeFrameIndex (an index into
 * an accompanying TimeFrame) and an EntityId (a unique identifier for the event).
 * 
 * ## Storage Backends
 * 
 * DigitalEventSeries supports three storage backends via a type-erased wrapper:
 * 
 * ### Owning Storage (DigitalEventStorageType::Owning)
 * - **Default storage type** for newly created series
 * - Owns event data in Structure-of-Arrays (SoA) layout for cache efficiency
 * - Supports all mutation operations (addEvent, removeEvent, clear)
 * - Events are always maintained in sorted order by time
 * - O(log n) lookups by time, O(1) lookups by EntityId via hash map
 * 
 * ### View Storage (DigitalEventStorageType::View)
 * - **Zero-copy filtered view** of another series
 * - Created via createView() factory methods
 * - References source data via index vector; no data copying
 * - Supports filtering by time range or EntityId set
 * - **Read-only**: mutation operations throw std::runtime_error
 * - Returns valid cache if view indices are contiguous
 * 
 * ### Lazy Storage (DigitalEventStorageType::Lazy)
 * - **On-demand computation** from transform views
 * - Created via createFromView() template method
 * - Stores a C++20 ranges view that computes EventWithId on access
 * - Useful for transform pipelines without materializing intermediate results
 * - **Read-only**: mutation operations throw std::runtime_error
 * - Always returns invalid cache (forces virtual dispatch)
 * 
 * ## TimeFrame Integration
 * 
 * Each event's time is stored as a TimeFrameIndex, which is an index into the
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
 *   locks. When bound to an `EntityRegistry`, mutators automatically mint, rebind, or tombstone
 *   per-event `EntityId`s and advance `version()` on real storage changes.
 * - **Single-pass deletion, transfer, & copy receipts:** `deleteByEntityIdsWithReceipt()`,
 *   `moveByEntityIdsWithReceipt()`, `moveByEntityIdsAtTimesWithReceipt()`,
 *   `copyByEntityIdsWithReceipt()`, and `addEventsWithReceipt()` return `RemovalReceipt`,
 *   `TransferReceipt`, `CopyReceipt`, and `PiecewiseRunMap` descriptors computed directly during
 *   the sorted storage pass (`0` heap allocations on no-op, `0` `materialize()` copies on View or
 *   Lazy sources), allowing provenance-recording callers to construct `MappingDescriptor` edges
 *   without snapshotting before/after container state.
 * - **Zero-copy owning spans:** `owningEventsSpan()` and `owningEntityIdsSpan()` expose read-only
 *   contiguous spans over `OwningDigitalEventStorage` (`{}` on View, Lazy, or trial-relative
 *   storage) for zero-allocation batch tombstoning and in-place revision carry-forward.
 * 
 * @see DigitalEventStorage.hpp for storage implementation details
 * @see ClockTicksWithId for the element type returned by view()
 * @see TimeFrame for time base management
 * @see ContainerIdentity for intrinsic container identity and version tracking
 * @see EntityRegistry for session entity liveness and provenance storage
 * @see EntityMutationReceipts for the container mutation receipt contract (`RemovalReceipt`, `TransferReceipt`, `CopyReceipt`)
 * @note Owns sorted event storage (absolute `TimeFrameIndex` or trial-relative `ClockTicks`),
 *       Copy-on-Write views, per-event `EntityId` slots, and structural removal receipts; semantic
 *       operation recipes, session provenance graphs, and cross-container orchestration reside in
 *       `EntityRegistry` and upper-tier callers.
 */

#include "DigitalTimeSeries/EventWithId.hpp"
#include "Entity/ContainerIdentity.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "storage/DigitalEventStorage.hpp"

#include <cassert>
#include <compare>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class EntityRegistry;
struct FreshContainerBindRequest;
struct FreshContainerBindResult;


/**
 * @brief A sorted collection of discrete time events with entity tracking
 * 
 * DigitalEventSeries stores events as (TimeFrameIndex, EntityId) pairs, maintaining
 * events in sorted order by time. Each event represents a discrete occurrence at a
 * specific time point (compare to DigitalIntervalSeries for time ranges).
 * 
 * ## Primary Interface
 * 
 * - **view()**: Returns a lazy range of ClockTicksWithId objects for iteration
 * - **getStoredEvent()**: Returns index-space event time at storage index (save/export)
 * - **viewInRange()**: Returns events in a time range (requires TimeFrame for conversion)
 * - **addEvent()/removeEvent()**: Modify events (owning storage only)
 * - **createView()/createFromView()**: Create view/lazy backed series
 * - **materialize()**: Convert any storage type to owning storage
 * 
 * ## Storage Backends
 * 
 * The class supports three storage backends (Owning, View, Lazy) that provide
 * different performance tradeoffs. See @ref Digital_Event_Series.hpp for details.
 * 
 * ## Example Usage
 * 
 * ```cpp
 * // Create and populate a series
 * DigitalEventSeries series;
 * series.setTimeFrame(my_time_frame);
 * series.addEvent(TimeFrameIndex{100});
 * series.addEvent(TimeFrameIndex{200});
 * 
 * // Iterate all events
 * for (auto event : series.view()) {
 *     std::cout << "Event at " << event.time().getValue() 
 *               << " with id " << event.id().getValue() << "\n";
 * }
 * 
 * // Query range with timeframe conversion
 * for (auto event : series.viewInRange(start, end, other_timeframe)) {
 *     process(event);
 * }
 * 
 * // Create filtered view
 * auto filtered = DigitalEventSeries::createView(
 *     std::make_shared<DigitalEventSeries>(series),
 *     TimeFrameIndex{50}, TimeFrameIndex{150});
 * ```
 * 
 * @note Events are always sorted by time. Duplicate times are rejected.
 * @note View and Lazy storage are read-only; mutations throw std::runtime_error.
 * 
 * @see ClockTicksWithId for element accessors (time(), id(), value())
 * @see DigitalIntervalSeries for time interval data
 */
class DigitalEventSeries : public ObserverData {
public:
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<DigitalEventSeries, ClockTicks> {
        static constexpr std::string_view type_name{"DigitalEventSeries"};
        static constexpr DM_DataType dm_data_type = DM_DataType::DigitalEvent;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = true;
    };

    /**
     * @brief Default constructor creating an empty series with owning storage
     */
    DigitalEventSeries();

    /**
     * @brief Construct from a vector of event times
     * 
     * Events are sorted and de-duplicated during construction.
     * 
     * @param event_vector Vector of event times (will be sorted/deduplicated)
     */
    explicit DigitalEventSeries(std::vector<TimeFrameIndex> event_vector);

    /**
     * @brief Construct from parallel vectors of event times and pre-existing EntityIds.
     *
     * Events and their aligned EntityIds are sorted together by timestamp and deduplicated
     * (keeping the first entry for any duplicate timestamp).
     *
     * @param event_vector Vector of event times in internal storage coordinates.
     * @param entity_ids Aligned vector of EntityIds (must have the same size as @p event_vector).
     * @throws std::invalid_argument if @p event_vector and @p entity_ids have different sizes.
     */
    DigitalEventSeries(std::vector<TimeFrameIndex> event_vector,
                       std::vector<EntityId> entity_ids);

    // =============================================================
    // ==================== RANGES INTERFACE =======================
    // =============================================================

    /**
     * @brief Get a std::ranges compatible view of the series in clock-tick time.
     *
     * For absolute-time series, returns ClockTicks mapped through the series TimeFrame.
     * For relative-time series, returns stored relative ClockTicks directly (no TimeFrame).
     *
     * @pre For absolute-time series, @ref getTimeFrame() must be non-null
     * @see getStoredEvent for index-space access (save/export)
     * @see getStoredRelativeEvent for relative storage export
     */
    [[nodiscard]] auto view() const {
        return std::views::iota(size_t{0}, size()) | std::views::transform([this](size_t idx) -> ClockTicksWithId {
                   if (storesRelativeTimes()) {
                       if (_cached_storage.isValid() &&
                           _cached_storage.time_domain == DigitalEventTimeDomain::RelativeClockTicks) {
                           return ClockTicksWithId(
                                   _cached_storage.getRelativeEvent(idx),
                                   _cached_storage.getEntityId(idx));
                       }
                       return ClockTicksWithId(
                               _storage.getRelativeEvent(idx),
                               _storage.getEntityId(idx));
                   }

                   TimeFrame const * time_frame = _time_frame.get();
                   assert(time_frame != nullptr && "view() requires series time frame");
                   if (_cached_storage.isValid() &&
                       _cached_storage.time_domain == DigitalEventTimeDomain::TimeFrameIndex) {
                       return ClockTicksWithId(
                               time_frame->getTimeAtIndex(_cached_storage.getEvent(idx)),
                               _cached_storage.getEntityId(idx));
                   }
                   return ClockTicksWithId(
                           time_frame->getTimeAtIndex(_storage.getEvent(idx)),
                           _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get the stored event time at a flat storage index in TimeFrameIndex space.
     *
     * Use for save/export and other persistence paths that must write index coordinates.
     *
     * @param index Flat index in [0, size())
     * @return TimeFrameIndex from internal storage
     * @throws std::runtime_error if storage uses relative ClockTicks
     */
    [[nodiscard]] TimeFrameIndex getStoredEvent(size_t index) const {
        if (storesRelativeTimes()) {
            throw std::runtime_error(
                    "getStoredEvent() is not valid for relative-time series; use getStoredRelativeEvent()");
        }
        return _storage.getEvent(index);
    }

    /**
     * @brief Get the stored relative event time at a flat storage index.
     *
     * @param index Flat index in [0, size())
     * @return ClockTicks from internal relative storage
     */
    [[nodiscard]] ClockTicks getStoredRelativeEvent(size_t index) const {
        return _storage.getRelativeEvent(index);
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
     * @brief Add a new event at the specified time
     * 
     * Maintains sorted order. Duplicate times are rejected (no-op).
     * 
     * @param event_time The time index for the new event
     * @throws std::runtime_error if storage is View or Lazy (read-only)
     * @perf_role DigitalEventSeries::monotonic_append
     * @perf_time NlgN
     * @perf_alloc linear_bytes
     */
    void addEvent(TimeFrameIndex event_time);

    /**
     * @brief Add a new event at a physical `ClockTicks` timestamp.
     *
     * Resolves @p time against `_time_frame` under @p mode (falling back 1:1 to
     * `TimeFrameIndex{time.getValue()}` when unbound). No-ops without mutating storage if
     * resolution yields `std::nullopt` (empty clock or `ClockLookupMode::Exact` miss) or if an
     * event already exists at the resolved frame.
     *
     * @param time Physical clock timestamp for the new event.
     * @param mode Lookup policy (`Nearest` default, `Exact` opt-in).
     * @throws std::runtime_error if storage is View, Lazy, or Relative (read-only).
     */
    void addEvent(ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Remove an event at the specified time
     * 
     * @param event_time The time index of the event to remove
     * @return true if an event was removed, false if no event existed at that time
     * @throws std::runtime_error if storage is View or Lazy (read-only)
     */
    bool removeEvent(TimeFrameIndex event_time);

    /**
     * @brief Remove an event at a physical `ClockTicks` timestamp.
     *
     * Resolves @p time against `_time_frame` under @p mode (falling back 1:1 when unbound).
     * Returns `false` without mutating storage if resolution yields `std::nullopt` or no event
     * exists at the resolved frame.
     *
     * @param time Physical clock timestamp of the event to remove.
     * @param mode Lookup policy (`Nearest` default, `Exact` opt-in).
     * @return `true` if an event was removed, `false` otherwise.
     * @throws std::runtime_error if storage is View, Lazy, or Relative (read-only).
     */
    bool removeEvent(ClockTicks time, ClockLookupMode mode = ClockLookupMode::Nearest);

    /**
     * @brief Get the number of events in the series
     * @return Number of events
     */
    [[nodiscard]] size_t size() const { return _storage.size(); }

    /**
     * @brief Add a new event at the specified time with a specific EntityId
     * 
     * Maintains sorted order. Duplicate times are rejected (no-op).
     * Used internally for move operations to preserve entity IDs.
     * 
     * @param event_time The time index for the new event
     * @param entity_id The EntityId to assign to the event
     * @param notify Whether to notify observers after the operation
     * @throws std::runtime_error if storage is View or Lazy (read-only)
     */
    void addEvent(TimeFrameIndex event_time, EntityId entity_id, NotifyObservers notify);

    /**
     * @brief Remove all events from the series
     * @throws std::runtime_error if storage is View or Lazy (read-only)
     */
    void clear();

    // ========== Entity-Based Bulk Operations ==========

    /**
     * @brief Move events with specific EntityIds to another DigitalEventSeries
     * 
     * Moves all events matching the given EntityIds to the target series.
     * Moved events preserve their EntityIds in the target and are removed
     * from this series.
     * 
     * @param target The target series to move events to
     * @param entity_ids Set of EntityIds to move
     * @param notify If Yes, both source and target notify observers after the operation
     * @return The number of events actually moved
     * @throws std::runtime_error if either source or target storage is View or Lazy
     */
    std::size_t moveByEntityIds(DigitalEventSeries & target,
                                std::unordered_set<EntityId> const & entity_ids,
                                NotifyObservers notify);

    /**
     * @brief Move events matching @p entity_ids into @p target and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::TransferReceipt (`0` heap allocations on no-op).
     *
     * Events whose timestamp is already occupied in @p target remain intact in this series.
     *
     * @param out_moved_ids Optional set cleared and populated with non-zero `EntityId`s actually transferred.
     * @throws std::runtime_error if either source or target storage is View, Lazy, or Relative
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::TransferReceipt moveByEntityIdsWithReceipt(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            std::unordered_set<EntityId> * out_moved_ids = nullptr);

    /**
     * @brief Move events with specific EntityIds to another DigitalEventSeries at explicit target timestamps
     *
     * Supports cross-clock transfers (with converted destination timestamps) and exact-timestamp
     * undo restoration while preserving EntityIds. If a mapped target timestamp is already occupied
     * in @p target (or claimed by an earlier event in the same batch), that colliding event stays
     * intact in this series.
     *
     * @param target The target series to move events to
     * @param target_times_by_id Map from EntityId to destination TimeFrameIndex in @p target
     * @param notify If Yes, both source and target notify observers after the operation
     * @return The number of events actually moved
     * @throws std::runtime_error if either source or target storage is View, Lazy, or Relative
     */
    std::size_t moveByEntityIdsAtTimes(
            DigitalEventSeries & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify);

    /**
     * @brief Move events to @p target at explicit per-entity timestamps and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::TransferReceipt (`0` heap allocations on no-op).
     *
     * @param out_moved_ids Optional set cleared and populated with non-zero `EntityId`s actually transferred.
     * @throws std::runtime_error if either source or target storage is View, Lazy, or Relative
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::TransferReceipt moveByEntityIdsAtTimesWithReceipt(
            DigitalEventSeries & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify = NotifyObservers::Yes,
            std::unordered_set<EntityId> * out_moved_ids = nullptr);

    /**
     * @brief Copy events with specific EntityIds to another DigitalEventSeries
     * 
     * Copies all events matching the given EntityIds to the target series.
     * Copied events receive fresh EntityIds in the target when the target is bound
     * to an EntityRegistry (via addEvent).
     * 
     * @param target The target series to copy events to
     * @param entity_ids Set of EntityIds to copy
     * @param notify If Yes, the target notifies observers after the operation
     * @return The number of events actually copied
     */
    std::size_t copyByEntityIds(DigitalEventSeries & target,
                                std::unordered_set<EntityId> const & entity_ids,
                                NotifyObservers notify);

    /**
     * @brief Copy events matching @p entity_ids (directly from Owning, View, or Lazy storage
     *        without materializing temporary containers) into @p target and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::CopyReceipt (`0` heap allocations on no-op).
     *
     * Colliding destination timestamps are skipped cleanly; when @p src_time_frame and
     * @p dst_time_frame are both non-null and differ, converts timestamps before insertion.
     *
     * @param out_minted_dst_ids Optional set cleared and populated with fresh non-zero `EntityId`s minted in @p target.
     * @throws std::runtime_error if source is relative-time or @p target is View, Lazy, or relative-time
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify = NotifyObservers::Yes,
            TimeFrame const * src_time_frame = nullptr,
            TimeFrame const * dst_time_frame = nullptr,
            std::unordered_set<EntityId> * out_minted_dst_ids = nullptr) const;

    /**
     * @brief Batch-insert event timestamps (skipping duplicates, minting fresh `EntityId`s in one
     *        `EntityRegistry` lock when bound) and return the retained-element `before -> after`
     *        @ref Neuralyzer::Entity::Lineage::PiecewiseRunMap (`std::nullopt` when no new events were added).
     *
     * @throws std::runtime_error if storage is View, Lazy, or Relative
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::PiecewiseRunMap>
    addEventsWithReceipt(
            std::span<TimeFrameIndex const> event_times,
            NotifyObservers notify = NotifyObservers::Yes);

    /**
     * @brief Delete events with specific EntityIds from this series
     * 
     * Removes all events matching the given EntityIds.
     * 
     * @param entity_ids Set of EntityIds to delete
     * @param notify If Yes, observers are notified after the operation
     * @return The number of events actually deleted
     * @throws std::runtime_error if storage is View or Lazy (read-only)
     */
    std::size_t deleteByEntityIds(std::unordered_set<EntityId> const & entity_ids,
                                  NotifyObservers notify);

    /**
     * @brief Delete events matching @p entity_ids in a single $O(N)$ pass and return a
     *        @ref Neuralyzer::Entity::Lineage::RemovalReceipt (`0` heap allocations on no-op).
     *
     * @throws std::runtime_error if storage is View, Lazy, or relative-time (read-only for entity deletion)
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::RemovalReceipt
    deleteByEntityIdsWithReceipt(std::unordered_set<EntityId> const & entity_ids,
                                 NotifyObservers notify = NotifyObservers::Yes);

    // ========== Entity Lookup Methods ==========

    /**
     * @brief Resolve a non-zero @p entity_id to its internal stored `TimeFrameIndex`.
     *
     * Operates in $O(1)$ (`0` locks, `0` hash allocations) via @ref LazyEntityIdIndex Tier 1
     * on contiguous owning/view series and lazy Tier 2 flat hashing after out-of-order edits.
     * Returns `std::nullopt` for sentinel `EntityId{0}`, absent IDs, or relative-time series.
     *
     * @param entity_id EventEntity ID to look up
     * @return Internal `TimeFrameIndex`, or `std::nullopt` if absent or relative-time
     * @see getEventByEntityId for physical `ClockTicks` resolution
     */
    [[nodiscard]] std::optional<TimeFrameIndex> findTimeByEntityId(EntityId entity_id) const;

    /**
     * @brief Resolve a non-zero @p entity_id to its physical (or trial-relative) `ClockTicks`.
     *
     * For absolute-time series, maps the stored `TimeFrameIndex` through @ref getTimeFrame()
     * (returns `std::nullopt` if no `TimeFrame` is attached). For relative-time series,
     * returns the stored relative `ClockTicks` directly.
     *
     * @param entity_id EventEntity ID to look up
     * @return `ClockTicks` timestamp of the event, or `std::nullopt` if absent
     */
    [[nodiscard]] std::optional<ClockTicks> getEventByEntityId(EntityId entity_id) const;

    // ========== Range Queries (Public - Require TimeFrame) ==========

    /**
     * @brief Get events in a time range as a lazy view of ClockTicksWithId objects
     *
     * This is the primary range query interface. It requires a source TimeFrame
     * parameter to enable proper time conversion when the query time base differs
     * from the series' internal time base.
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     *
     * @param start_index Start time index (inclusive)
     * @param stop_index Stop time index (inclusive)
     * @param source_time_frame The time frame that start_index/stop_index are expressed in
     * @return Lazy view of ClockTicksWithId objects in the range
     * @perf_role DigitalEventSeries::steady_query
     * @perf_time NlgN
     * @perf_alloc zero
     */
    [[nodiscard]] auto viewInRange(TimeFrameIndex start_index,
                                   TimeFrameIndex stop_index,
                                   TimeFrame const & source_time_frame) const {
        if (storesRelativeTimes()) {
            throw std::runtime_error(
                    "viewInRange() requires absolute-time series; use viewInRelativeRange()");
        }
        assert(_time_frame != nullptr && "viewInRange requires series time frame");
        auto [start_idx, end_idx] = _getTimeRangeIndices(start_index, stop_index, source_time_frame);
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(start_idx, end_idx) | std::views::transform([this, time_frame](size_t idx) {
                   return ClockTicksWithId(
                           time_frame->getTimeAtIndex(_storage.getEvent(idx)),
                           _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get events within an inclusive physical `ClockTicksInterval` as a lazy view of `ClockTicksWithId`.
     *
     * For absolute-time series, resolves @p interval against `_time_frame` to the exact inclusive
     * range of stored frames whose clock timestamps lie within `[interval.start, interval.end]`
     * (falling back 1:1 when `_time_frame == nullptr`, and returning an empty view on inverted
     * intervals, empty clocks, or out-of-range bounds). For relative-time series, queries stored
     * relative `ClockTicks` directly.
     */
    [[nodiscard]] auto viewInRange(ClockTicksInterval const & interval) const {
        bool const is_relative = storesRelativeTimes();
        std::pair<size_t, size_t> range{0U, 0U};
        if (is_relative) {
            if (interval.start <= interval.end) {
                range = _storage.getRelativeTimeRange(interval.start, interval.end);
            }
        } else if (auto const resolved = _resolveClockTicksRange(interval); resolved.has_value()) {
            range = _storage.getTimeRange(resolved->start, resolved->end);
        }
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(range.first, range.second) |
               std::views::transform([this, is_relative, time_frame](size_t idx) -> ClockTicksWithId {
                   if (is_relative) {
                       return ClockTicksWithId(
                               _storage.getRelativeEvent(idx),
                               _storage.getEntityId(idx));
                   }
                   ClockTicks const ticks =
                           time_frame != nullptr
                                   ? time_frame->getTimeAtIndex(_storage.getEvent(idx))
                                   : ClockTicks{_storage.getEvent(idx).getValue()};
                   return ClockTicksWithId(ticks, _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get events within inclusive physical `[start, end]` bounds as a lazy view of `ClockTicksWithId`.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] auto viewInRange(ClockTicks start, ClockTicks end) const {
        return viewInRange(ClockTicksInterval{start, end});
    }

    /**
     * @brief Get events in a relative ClockTicks range as a lazy view of ClockTicksWithId objects.
     *
     * @pre storesRelativeTimes() == true
     * @param start Start relative time (inclusive)
     * @param end End relative time (inclusive)
     * @return Lazy view of ClockTicksWithId objects in the range
     */
    [[nodiscard]] auto viewInRelativeRange(ClockTicks start, ClockTicks end) const {
        auto [start_idx, end_idx] = _storage.getRelativeTimeRange(start, end);
        return std::views::iota(start_idx, end_idx) | std::views::transform([this](size_t idx) {
                   if (_cached_storage.isValid() &&
                       _cached_storage.time_domain == DigitalEventTimeDomain::RelativeClockTicks) {
                       return ClockTicksWithId(
                               _cached_storage.getRelativeEvent(idx),
                               _cached_storage.getEntityId(idx));
                   }
                   return ClockTicksWithId(
                           _storage.getRelativeEvent(idx),
                           _storage.getEntityId(idx));
               });
    }

    /**
     * @brief Get event times in a range as a lazy view of clock ticks.
     *
     * @pre series time frame must be set (@ref getTimeFrame() non-null)
     *
     * @param start_index Start time index (inclusive)
     * @param stop_index Stop time index (inclusive)
     * @param source_time_frame The time frame that start_index/stop_index are expressed in
     * @return Lazy view of ClockTicks values in the range
     */
    [[nodiscard]] auto viewTimesInRange(TimeFrameIndex start_index,
                                        TimeFrameIndex stop_index,
                                        TimeFrame const & source_time_frame) const {
        if (storesRelativeTimes()) {
            throw std::runtime_error(
                    "viewTimesInRange() requires absolute-time series; use viewInRelativeRange()");
        }
        assert(_time_frame != nullptr && "viewTimesInRange requires series time frame");
        auto [start_idx, end_idx] = _getTimeRangeIndices(start_index, stop_index, source_time_frame);
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(start_idx, end_idx) | std::views::transform([this, time_frame](size_t idx) {
                   return time_frame->getTimeAtIndex(_storage.getEvent(idx));
               });
    }

    /**
     * @brief Get event timestamps within an inclusive physical `ClockTicksInterval` as a lazy view of `ClockTicks`.
     *
     * Supports both absolute-time series (resolved against `_time_frame`, with 1:1 fallback when
     * unbound) and relative-time series.
     */
    [[nodiscard]] auto viewTimesInRange(ClockTicksInterval const & interval) const {
        bool const is_relative = storesRelativeTimes();
        std::pair<size_t, size_t> range{0U, 0U};
        if (is_relative) {
            if (interval.start <= interval.end) {
                range = _storage.getRelativeTimeRange(interval.start, interval.end);
            }
        } else if (auto const resolved = _resolveClockTicksRange(interval); resolved.has_value()) {
            range = _storage.getTimeRange(resolved->start, resolved->end);
        }
        TimeFrame const * time_frame = _time_frame.get();
        return std::views::iota(range.first, range.second) |
               std::views::transform([this, is_relative, time_frame](size_t idx) -> ClockTicks {
                   if (is_relative) {
                       return _storage.getRelativeEvent(idx);
                   }
                   return time_frame != nullptr
                                  ? time_frame->getTimeAtIndex(_storage.getEvent(idx))
                                  : ClockTicks{_storage.getEvent(idx).getValue()};
               });
    }

    /**
     * @brief Get event timestamps within inclusive physical `[start, end]` bounds as a lazy view of `ClockTicks`.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] auto viewTimesInRange(ClockTicks start, ClockTicks end) const {
        return viewTimesInRange(ClockTicksInterval{start, end});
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
     * @return std::shared_ptr<TimeFrame> The current time frame
     */
    [[nodiscard]] std::shared_ptr<TimeFrame> getTimeFrame() const { return _time_frame; }

    // ========== Identity ==========

    /**
     * @brief Set the identity context for automatic EntityId assignment
     * 
     * Registers (or binds to) the `ContainerEntity` for @p data_key in @p registry so
     * events added via `addEvent()` automatically receive owned `EventEntity` IDs.
     * 
     * @param data_key The key identifying this container in the registry
     * @param registry Pointer to the EntityRegistry (`nullptr` unbinds)
     */
    void setIdentityContext(std::string const & data_key, EntityRegistry * registry);

    /**
     * @brief Bind directly to a `ContainerEntity` slot in `EntityRegistry`.
     */
    void bindContainerIdentity(std::shared_ptr<EntityRegistry> const & registry,
                               EntityId container_id,
                               std::uint32_t synced_version = 0U) noexcept;

    /**
     * @brief Single-lock fresh container registration probe + batch `EventEntity` assignment.
     *
     * @see FreshContainerBindRequest
     * @see EntityRegistry::tryRegisterFreshContainer
     */
    [[nodiscard]] FreshContainerBindResult tryBindFreshContainer(
            std::shared_ptr<EntityRegistry> const & registry,
            FreshContainerBindRequest const & request);

    /**
     * @brief Assign Mode 2 (`InPlaceRevision`) `EventEntity` IDs and bind to @p container_id.
     */
    void assignRevisionEntityIds(std::shared_ptr<EntityRegistry> const & registry,
                                 EntityId container_id,
                                 std::uint32_t synced_version,
                                 std::vector<EntityId> assigned_ids);

    /**
     * @brief Read-only contiguous span of sorted event `TimeFrameIndex` values when backed by
     *        absolute-time `OwningDigitalEventStorage` (empty span on View, Lazy, or Relative storage).
     */
    [[nodiscard]] std::span<TimeFrameIndex const> owningEventsSpan() const noexcept;

    /**
     * @brief Read-only contiguous span of owned `EventEntity` IDs when backed by
     *        absolute-time `OwningDigitalEventStorage` (empty span on View, Lazy, or Relative storage).
     */
    [[nodiscard]] std::span<EntityId const> owningEntityIdsSpan() const noexcept;

    /**
     * @brief Atomically register this container and batch-assign all owned `EventEntity` IDs
     *        under a single `EntityRegistry` mutex lock (`DataManager::setData` fast path).
     */
    EntityId bindAndRebuildEntityIds(std::string_view data_key,
                                     std::shared_ptr<EntityRegistry> const & registry,
                                     EntityId clock_entity_id);

    /**
     * @brief Allocate or reuse a single unbound preview `ContainerEntity` (`key == ""`)
     *        for interactive widget previews, automatically cleaned up on destruction if unsaved.
     */
    [[nodiscard]] EntityId bindDetachedPreview(
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId clock_entity_id = EntityId{0});

    /**
     * @brief Return the `ContainerEntity` ID assigned to this series (`EntityId{0}` if unbound).
     */
    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    /**
     * @brief Access the embedded `ContainerIdentity` for this series.
     */
    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    /**
     * @brief Rebuild all EntityIds for existing events
     * 
     * Assigns new unique EntityIds to all events using the current identity context.
     * Requires setIdentityContext() or bindContainerIdentity() to have been called first.
     */
    void rebuildAllEntityIds();

    // ========== Storage Type Queries ==========

    /**
     * @brief Check if storage is a view (doesn't own data)
     */
    [[nodiscard]] bool isView() const { return _storage.isView(); }

    /**
     * @brief Check if storage is lazy-evaluated
     */
    [[nodiscard]] bool isLazy() const { return _storage.isLazy(); }

    /**
     * @brief Check if events are stored as relative ClockTicks (no TimeFrame required for view()).
     */
    [[nodiscard]] bool storesRelativeTimes() const { return _storage.isRelative(); }

    /**
     * @brief Get the underlying storage type
     */
    [[nodiscard]] DigitalEventStorageType getStorageType() const { return _storage.getStorageType(); }

    /**
     * @brief Monotonically increasing 1-based revision counter incremented on every mutation of this series.
     *
     * @note Starts at 1 (`0` is reserved for invalid/uninitialized version slots). Unchanged by
     *       no-op mutations (e.g., adding a duplicate event, removing a non-existent event, or
     *       deleting/moving zero matching EntityIds). Views do not inherit a live version link;
     *       compare against a cached version to detect staleness in O(1).
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

    // ========== View and Lazy Factory Methods ==========

    /**
     * @brief Create a series with immutable relative ClockTicks storage.
     *
     * The resulting series has no TimeFrame and does not support mutation or createView().
     *
     * @param events Relative event times (sorted and deduplicated on construction)
     * @param entity_ids Optional entity IDs aligned with events before sorting
     * @return New series backed by relative owning storage
     */
    static std::shared_ptr<DigitalEventSeries> createFromRelativeClockTicks(
            std::vector<ClockTicks> events,
            std::vector<EntityId> entity_ids = {});

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by time range [start, end] inclusive.
     *
     * @param source Source series to create view from (owning, view, or lazy).
     * @param start Start time (inclusive).
     * @param end End time (inclusive).
     * @return New read-only series backed by view storage.
     *
     * @post The returned view observes an immutable snapshot of @p source at creation time.
     *       Subsequent mutations to @p source detach via Copy-on-Write and never alter, shift,
     *       or invalidate live views.
     * @post If @p source is already a view, the result strictly intersects with @p source's
     *       active subset and flattens to depth 1 (O(1) for contiguous range views).
     * @note Views register zero ObserverData callbacks; widgets observe @p source once and
     *       re-create views (or check @ref version()) when notified.
     * @note Thread-safety: once createView() returns, the returned view may be read on another
     *       thread concurrently with later mutations on @p source. Calling createView()
     *       concurrently with a mutation on the same @p source is undefined behavior.
     * @perf_role DigitalEventSeries::zero_copy_view
     * @perf_time (1)
     * @perf_alloc max_bytes=4096
     */
    static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            TimeFrameIndex start,
            TimeFrameIndex end);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by inclusive physical `ClockTicksInterval`.
     *
     * Resolves @p interval against @p source's `TimeFrame` to the exact inclusive range of frames
     * whose timestamps lie inside `[interval.start, interval.end]` (1:1 fallback when unbound).
     * Returns `nullptr` if @p source is `nullptr`, or an empty view when no frames fall in range.
     * For relative-time series, returns a filtered relative-time copy over `[interval.start, interval.end]`.
     */
    [[nodiscard]] static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            ClockTicksInterval const & interval);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by inclusive physical `[start, end]` bounds.
     */
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            ClockTicks start,
            ClockTicks end);

    /**
     * @brief Create a zero-copy CoW snapshot view filtering by EntityIds.
     *
     * @param source Source series to create view from (owning, view, or lazy).
     * @param entity_ids Set of EntityIds to include.
     * @return New read-only series backed by view storage.
     *
     * @post The returned view observes an immutable snapshot of @p source at creation time.
     *       Subsequent mutations to @p source detach via Copy-on-Write and never alter or
     *       invalidate live views.
     * @post If @p source is already a view, the result strictly intersects with @p source's
     *       active subset and flattens to depth 1.
     * @note Thread-safety: same handoff guarantee as the time-range createView() overload.
     */
    static std::shared_ptr<DigitalEventSeries> createView(
            std::shared_ptr<DigitalEventSeries const> const & source,
            std::unordered_set<EntityId> const & entity_ids);

    /**
     * @brief Create an O(1) immutable CoW snapshot covering all events in @p source.
     *
     * - If @p source is null, returns nullptr.
     * - If @p source is already a view, returns @p source directly (O(1), 0 allocations).
     * - If @p source is owning, wraps its shared storage in a full-range contiguous view (~200 B, 0 copies).
     * - If @p source is lazy or relative, materializes an independent snapshot preserving TimeFrame and EntityIds.
     *
     * @param source Source series to snapshot.
     * @return Immutable CoW snapshot containing the same events, EntityIds, and TimeFrame as @p source.
     * @post Subsequent mutations on @p source never modify, shift, or invalidate the returned snapshot.
     */
    [[nodiscard]] static std::shared_ptr<DigitalEventSeries const> createFullView(
            std::shared_ptr<DigitalEventSeries const> const & source);

    /**
     * @brief Create a lazy-evaluated series from a transform view
     * 
     * @tparam ViewType Random-access range type yielding EventWithId-like objects
     * @param view The transform view
     * @param num_elements Number of elements in the view
     * @param time_frame Optional time frame for the new series
     * @return New series backed by lazy storage
     */
    template<typename ViewType>
    static std::shared_ptr<DigitalEventSeries> createFromView(
            ViewType view,
            size_t num_elements,
            std::shared_ptr<TimeFrame> time_frame = nullptr);

    /**
     * @brief Materialize a lazy or view series into owning storage
     * 
     * Copies all events from the current storage into a new series with
     * owning storage. Useful when lazy evaluation is no longer desirable.
     * 
     * @return New series with owning storage containing all events
     */
    [[nodiscard]] std::shared_ptr<DigitalEventSeries> materialize() const;

private:
    DigitalEventStorageWrapper _storage;
    DigitalEventStorageCache _cached_storage;// Fast-path cache
    std::shared_ptr<TimeFrame> _time_frame{nullptr};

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
     * @brief Convert time range from source time frame to storage indices
     * 
     * @param start_index Start time index in source_time_frame
     * @param stop_index Stop time index in source_time_frame
     * @param source_time_frame The time frame the indices are expressed in
     * @return Pair of (start_storage_idx, end_storage_idx) for use with storage
     */
    [[nodiscard]] std::pair<size_t, size_t> _getTimeRangeIndices(
            TimeFrameIndex start_index,
            TimeFrameIndex stop_index,
            TimeFrame const & source_time_frame) const {
        // Fast path: same time frame or no conversion needed
        if (&source_time_frame == _time_frame.get() || !_time_frame.get()) {
            return _storage.getTimeRange(start_index, stop_index);
        }
        // Convert to our time frame
        auto [target_start, target_stop] = convertTimeFrameRange(
                start_index, stop_index, source_time_frame, *_time_frame);
        return _storage.getTimeRange(target_start, target_stop);
    }

    // Cache management
    void _cacheOptimizationPointers();
    void _assertCacheCoherent() const;
    Neuralyzer::Entity::Lineage::RemovalReceipt _deleteByEntityIdsImpl(
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            bool build_receipt);
    Neuralyzer::Entity::Lineage::TransferReceipt _moveByEntityIdsImpl(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            bool build_receipt,
            std::unordered_set<EntityId> * out_moved_ids);
    Neuralyzer::Entity::Lineage::TransferReceipt _moveByEntityIdsAtTimesImpl(
            DigitalEventSeries & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify,
            bool build_receipt,
            std::unordered_set<EntityId> * out_moved_ids);
    std::pair<std::size_t, Neuralyzer::Entity::Lineage::CopyReceipt> _copyByEntityIdsImpl(
            DigitalEventSeries & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            TimeFrame const * src_time_frame,
            TimeFrame const * dst_time_frame,
            bool build_receipt,
            std::unordered_set<EntityId> * out_minted_dst_ids) const;

    // Intrinsic container identity & 1-based mutation counter
    ContainerIdentity _identity{};
};

// =============================================================================
// Template Implementation
// =============================================================================

template<typename ViewType>
std::shared_ptr<DigitalEventSeries> DigitalEventSeries::createFromView(
        ViewType view,
        size_t num_elements,
        std::shared_ptr<TimeFrame> time_frame) {
    auto result = std::make_shared<DigitalEventSeries>();
    result->_storage = DigitalEventStorageWrapper{
            LazyDigitalEventStorage<ViewType>{std::move(view), num_elements}};
    result->_time_frame = std::move(time_frame);
    result->_cacheOptimizationPointers();
    return result;
}

#endif//BEHAVIORTOOLBOX_DIGITAL_EVENT_SERIES_HPP

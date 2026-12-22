/**
 * @file RaggedTimeSeries.hpp
 * @brief Structure-of-Arrays ragged time series template base for PointData, LineData, and MaskData.
 *
 * Models variable-multiplicity per-frame spatial observations (`Point2D<float>`, `Line2D`, `Mask2D`)
 * across Owning, Copy-on-Write View, and Lazy range storage backends, associating each discrete
 * element with a session `EntityId` and an internal `TimeFrameIndex` on an attached `TimeFrame`.
 *
 * ## Entity Identity & Mutation Receipts
 * - **Container & element identity:** An embedded `ContainerIdentity` tracks `containerId()` and
 *   1-based `version()`. Unbound, copied, and Copy-on-Write view instances incur zero
 *   `EntityRegistry` locks; when bound to an `EntityRegistry`, mutators mint, rebind, or tombstone
 *   per-element `EntityId`s and advance `version()` on real storage changes.
 * - **Single-pass mutation receipts:** Element-removal (`clearByEntityIdsWithReceipt`,
 *   `clearAtTimeWithReceipt`), partition-transfer (`moveByEntityIdsWithReceipt`,
 *   `moveByEntityIdsAtTimesWithReceipt`), subset-copy (`copyByEntityIdsWithReceipt`), and batch
 *   insertion (`addEntriesWithReceipt`) methods return `RemovalReceipt`, `TransferReceipt`,
 *   `CopyReceipt`, and `PiecewiseRunMap` descriptors computed directly during the storage pass
 *   (`0` heap allocations on no-op), allowing provenance-recording callers to construct
 *   `MappingDescriptor` edges without snapshotting before/after container state.
 *
 * @see OwningRaggedStorage.hpp for contiguous SoA storage layout
 * @see ContainerIdentity for intrinsic container identity and version tracking
 * @see EntityRegistry for session entity liveness and provenance storage
 * @see EntityMutationReceipts for the container mutation receipt contract (`RemovalReceipt`, `TransferReceipt`, `CopyReceipt`)
 * @note Owns ragged SoA/View/Lazy storage, `ImageSize` metadata, per-element `EntityId` slots, and
 *       structural mutation receipts; semantic operation recipes, session provenance graphs, and
 *       cross-container orchestration reside in `EntityRegistry` and upper-tier callers.
 */

#ifndef RAGGED_TIME_SERIES_HPP
#define RAGGED_TIME_SERIES_HPP

#include "RaggedTimeSeries/storage/LazyRaggedStorage.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/ContainerIdentity.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"    // TimeFrame and TimeFrameIndex
#include "TimeFrame/interval_data.hpp"//

#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

template<typename TData>
class RaggedTimeSeriesView;

/**
 * @brief Base template class for ragged time series data structures.
 *
 * RaggedTimeSeries provides a unified interface for time series data where
 * multiple unique entries can exist at each timestamp. Each entry has a unique
 * EntityId for tracking and manipulation.
 *
 * This base class manages:
 * - Structure-of-Arrays (SoA) time series storage (`_times`, `_data`, `_entity_ids`)
 * - Image size metadata
 * - TimeFrame association
 * - Intrinsic `ContainerIdentity` (`containerId()`, `version()`) and automatic `EntityId` lifecycle
 * - Single-pass structural mutation receipts (`RemovalReceipt`, `TransferReceipt`, `CopyReceipt`)
 *
 * Derived classes (LineData, MaskData, PointData) specialize the template parameter
 * TData and provide domain-specific operations.
 *
 * @tparam TData The data type stored in each entry (e.g., Line2D, Mask2D, Point2D<float>)
 */
template<typename TData>
class RaggedTimeSeries : public ObserverData {
public:
    // ========== Element Type (for concept-compliant iteration) ==========

    /**
     * @brief Element type for flattened iteration over ragged time series
     * 
     * This struct combines time, data, and entity_id into a single element
     * that satisfies the TimeSeriesElement and EntityElement concepts.
     * Used by the `elements()` method for concept-compliant iteration.
     * 
     * @see TimeSeriesConcepts.hpp for concept definitions
     */
    struct RaggedElement {
        TimeFrameIndex _time{0};
        TData const * _data_ptr{nullptr};
        EntityId _entity_id{0};

        RaggedElement() = default;

        RaggedElement(TimeFrameIndex t, TData const & data, EntityId eid)
            : _time(t),
              _data_ptr(&data),
              _entity_id(eid) {}

        // ========== Standardized Accessors (for TimeSeriesElement/EntityElement concepts) ==========

        /**
         * @brief Get the time of this element
         * @return TimeFrameIndex The element timestamp
         */
        [[nodiscard]] constexpr TimeFrameIndex time() const noexcept { return _time; }

        /**
         * @brief Get the EntityId of this element
         * @return EntityId The entity identifier
         */
        [[nodiscard]] constexpr EntityId id() const noexcept { return _entity_id; }

        /**
         * @brief Get the data of this element
         * @return TData const& Reference to the element data
         */
        [[nodiscard]] TData const & data() const noexcept { return *_data_ptr; }

        /**
         * @brief Alias for data() - satisfies ValueElement concept
         * @return TData const& Reference to the element data
         */
        [[nodiscard]] TData const & value() const noexcept { return *_data_ptr; }
    };
    static_assert(std::is_trivially_copyable_v<RaggedElement>,
                  "RaggedElement must remain a zero-copy trivially copyable handle");

    // ========== Constructors ==========
    RaggedTimeSeries()
        : _cached_storage(_storage.tryGetCache()) {}

    virtual ~RaggedTimeSeries() = default;

    // Delete copy constructor and copy assignment
    RaggedTimeSeries(RaggedTimeSeries &&) = default;
    RaggedTimeSeries & operator=(RaggedTimeSeries &&) noexcept = default;
    RaggedTimeSeries(RaggedTimeSeries const &) = delete;
    RaggedTimeSeries & operator=(RaggedTimeSeries const &) = delete;

    /**
     * @brief Construct from a range of time-data pairs
     * 
     * Accepts any input range that yields pairs of (TimeFrameIndex, TData).
     * This enables efficient construction from transformed views, such as
     * pipeline outputs.
     * 
     * EntityIds will be automatically assigned during construction if an
     * identity context is set. Otherwise, EntityIds will be EntityId(0).
     * 
     * @tparam R Range type (must satisfy std::ranges::input_range)
     * @param time_data_pairs Range of (TimeFrameIndex, TData) pairs
     * @perf_role RaggedTimeSeries::bulk_move_construct
     * @perf_time N
     * @perf_alloc max_bytes_per_elem=400
     * 
     * @example
     * ```cpp
     * auto transformed = mask_data.elements() 
     *     | std::views::transform([](auto [time, entry]) { 
     *         return std::pair{time, skeletonize(entry.get().data)};
     *     });
     * auto new_masks = std::make_shared<MaskData>();
     * *new_masks = MaskData(transformed);  // Construct from view
     * ```
     */
    template<std::ranges::input_range R>
        requires requires(std::ranges::range_value_t<R> pair) {
            { pair.first } -> std::convertible_to<TimeFrameIndex>;
            { pair.second } -> std::convertible_to<TData>;
        }
    explicit RaggedTimeSeries(R && time_data_pairs)
        : RaggedTimeSeries() {
        if constexpr (std::ranges::sized_range<R>) {
            _storage.reserve(std::ranges::size(time_data_pairs));
        }
        // Compute once at compile time whether payloads from R can be moved safely:
        // true for prvalue/rvalue-yielding ranges (e.g. views::transform) or rvalue
        // owning (non-borrowed) containers (e.g. LineData(std::move(vec))).
        using RangeRef = std::ranges::range_reference_t<R>;
        constexpr bool range_owns_or_yields_rvalue =
                !std::is_reference_v<RangeRef> ||
                std::is_rvalue_reference_v<RangeRef> ||
                (!std::is_lvalue_reference_v<R> &&
                 !std::ranges::borrowed_range<std::remove_cvref_t<R>>);

        // Freshly constructed RaggedTimeSeries has no identity registry yet, so append
        // directly into _storage with EntityId(0) and refresh the storage cache once.
        _invalidateStorageCache();
        for (auto && [time, data]: time_data_pairs) {
            if constexpr (range_owns_or_yields_rvalue &&
                          !std::is_const_v<std::remove_reference_t<decltype(data)>>) {
                _storage.append(time, std::move(data), EntityId(0));
            } else {
                _storage.append(time, data, EntityId(0));
            }
        }
        _updateStorageCache();

        // Single notification at end after all data is loaded
        if (!_storage.empty()) {
            notifyObservers();
        }
    }

    // ========== Factory Methods for Views ==========

    /**
     * @brief Create a filtered copy containing only entries with specified EntityIds
     * 
     * This creates a new RaggedTimeSeries (with owning storage) containing
     * only the entries matching the provided EntityIds. The returned series
     * will have new EntityIds assigned if an identity context is set, or
     * will preserve the original EntityIds if no registry is set.
     * 
     * Note: This creates a copy, not a view. For zero-copy iteration,
     * use getDataByEntityIds() instead.
     * 
     * @param entity_ids Set of EntityIds to include in the filtered copy
     * @return New RaggedTimeSeries containing only matching entries
     * 
     * @see getDataByEntityIds() for lazy zero-copy access to filtered data
     */
    [[nodiscard]] RaggedTimeSeries<TData> createFilteredCopy(
            std::unordered_set<EntityId> const & entity_ids) const {

        RaggedTimeSeries<TData> result;
        result._image_size = _image_size;
        result.setTimeFrame(_time_frame);

        // If we have an identity context, the new series should get its own EntityIds
        // Otherwise, preserve the original EntityIds

        for (size_t i = 0; i < _storage.size(); ++i) {
            EntityId const eid = _storage.getEntityId(i);
            if (entity_ids.contains(eid)) {
                // Use addEntryAtTime to preserve EntityId when no registry
                // If a registry is set on result, addAtTime would generate new IDs
                result.addEntryAtTime(_storage.getTime(i), _storage.getData(i), eid, NotifyObservers::No);
            }
        }
        result._identity.edit_version = 1U;

        return result;
    }

    /**
     * @brief Create a filtered copy containing only entries in a time range
     * 
     * Creates a new RaggedTimeSeries (with owning storage) containing only
     * entries within the specified time range [start, end] (inclusive).
     * 
     * @param start_time Start of time range (inclusive)
     * @param end_time End of time range (inclusive)
     * @return New RaggedTimeSeries containing only entries in the time range
     */
    [[nodiscard]] RaggedTimeSeries<TData> createTimeRangeCopy(
            TimeFrameIndex start_time,
            TimeFrameIndex end_time) const {

        RaggedTimeSeries<TData> result;
        result._image_size = _image_size;
        result.setTimeFrame(_time_frame);

        for (size_t i = 0; i < _storage.size(); ++i) {
            TimeFrameIndex const time = _storage.getTime(i);
            if (time >= start_time && time <= end_time) {
                result.addEntryAtTime(time, _storage.getData(i), _storage.getEntityId(i), NotifyObservers::No);
            }
        }
        result._identity.edit_version = 1U;

        return result;
    }

    /**
     * @brief Create a zero-copy Copy-on-Write view over `[start_time, end_time]` (inclusive).
     *
     * For owning or existing view backends, returns an $O(\log T)$ contiguous slice (or sparse
     * index subset if the source has discontiguous out-of-order timestamp blocks) sharing
     * immutable ownership of the underlying `OwningRaggedStorage`. Nested views (view-of-a-view)
     * flatten directly to depth 1. Subsequent mutations on @p source detach via Copy-on-Write
     * without affecting any live view.
     *
     * For lazy backends, materializes the source once before slicing.
     *
     * @tparam SourceDerived Concrete `RaggedTimeSeries` or derived type (`PointData`, `LineData`, `MaskData`).
     * @param source Source series to slice (`nullptr` returns `nullptr`).
     * @param start_time Start `TimeFrameIndex` (inclusive).
     * @param end_time End `TimeFrameIndex` (inclusive).
     * @return Read-only view with unbound `ContainerIdentity` (`EntityId{0}`) sharing @p source's `TimeFrame` and `ImageSize`.
     *
     * @perf_role RaggedTimeSeries::zero_copy_view
     * @perf_time (1)
     * @perf_alloc max_bytes=4096
     */
    template<typename SourceDerived>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>>
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived>> createView(
            std::shared_ptr<SourceDerived> const & source,
            TimeFrameIndex start_time,
            TimeFrameIndex end_time) {
        using Derived = std::remove_const_t<SourceDerived>;
        if (!source) {
            return nullptr;
        }

        if (auto const * parent_view = source->_storage.template tryGet<ViewRaggedStorage<TData>>()) {
            auto shared_storage = parent_view->source();
            auto view_storage = ViewRaggedStorage<TData>{shared_storage};
            if (!shared_storage || start_time > end_time || parent_view->empty()) {
                view_storage.setContiguousTimeSlice(0U, 0U, 0U, 0U);
            } else if (parent_view->isContiguousRange() && parent_view->hasContiguousTimeSubspan()) {
                view_storage.filterSubspanByTimeRange(
                        parent_view->timeRangeSubspanStart(),
                        parent_view->timeRangeSubspanEnd(),
                        start_time,
                        end_time);
            } else {
                std::vector<size_t> matched;
                for (size_t i = 0; i < parent_view->size(); ++i) {
                    TimeFrameIndex const t = parent_view->getTime(i);
                    if (t >= start_time && t <= end_time) {
                        matched.push_back(parent_view->sourceIndex(i));
                    }
                }
                view_storage.setIndices(std::move(matched));
            }

            auto result = std::make_shared<Derived>();
            result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
            result->_time_frame = source->_time_frame;
            result->_image_size = source->_image_size;
            result->_updateStorageCache();
            return result;
        }

        auto shared_storage = source->_storage.getSharedOwningStorage();
        std::shared_ptr<Derived> materialized_holder;
        if (!shared_storage) {
            materialized_holder = source->template _materializeAs<Derived>();
            shared_storage = materialized_holder->_storage.getSharedOwningStorage();
        }

        auto view_storage = ViewRaggedStorage<TData>{std::move(shared_storage)};
        view_storage.filterByTimeRange(start_time, end_time);

        auto result = std::make_shared<Derived>();
        result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
        result->_time_frame = source->_time_frame;
        result->_image_size = source->_image_size;
        result->_updateStorageCache();
        return result;
    }

    /**
     * @brief Create a Copy-on-Write view filtered to entries matching @p entity_ids.
     *
     * Flattens view-of-a-view to depth 1 and resolves matching `EntityId`s in $O(K \log K)$
     * without copying `TData` payloads.
     */
    template<typename SourceDerived>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>>
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived>> createView(
            std::shared_ptr<SourceDerived> const & source,
            std::unordered_set<EntityId> const & entity_ids) {
        using Derived = std::remove_const_t<SourceDerived>;
        if (!source) {
            return nullptr;
        }

        if (auto const * parent_view = source->_storage.template tryGet<ViewRaggedStorage<TData>>()) {
            auto shared_storage = parent_view->source();
            std::vector<size_t> matched;
            matched.reserve(std::min(entity_ids.size(), parent_view->size()));
            for (EntityId const & eid: entity_ids) {
                if (auto const local_idx = parent_view->findByEntityId(eid)) {
                    matched.push_back(parent_view->sourceIndex(*local_idx));
                }
            }
            std::ranges::sort(matched);
            auto const u = std::ranges::unique(matched).begin();
            matched.erase(u, matched.end());

            auto view_storage = ViewRaggedStorage<TData>{std::move(shared_storage)};
            view_storage.setIndices(std::move(matched));

            auto result = std::make_shared<Derived>();
            result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
            result->_time_frame = source->_time_frame;
            result->_image_size = source->_image_size;
            result->_updateStorageCache();
            return result;
        }

        auto shared_storage = source->_storage.getSharedOwningStorage();
        std::shared_ptr<Derived> materialized_holder;
        if (!shared_storage) {
            materialized_holder = source->template _materializeAs<Derived>();
            shared_storage = materialized_holder->_storage.getSharedOwningStorage();
        }

        auto view_storage = ViewRaggedStorage<TData>{std::move(shared_storage)};
        view_storage.filterByEntityIds(entity_ids);

        auto result = std::make_shared<Derived>();
        result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
        result->_time_frame = source->_time_frame;
        result->_image_size = source->_image_size;
        result->_updateStorageCache();
        return result;
    }

    /**
     * @brief Create an $O(1)$ zero-copy full-series Copy-on-Write snapshot view.
     *
     * Returns @p source directly with `0` allocations when @p source is already a view;
     * materializes lazy sources into an independent owning snapshot.
     */
    template<typename SourceDerived>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>>
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived> const> createFullView(
            std::shared_ptr<SourceDerived> const & source) {
        using Derived = std::remove_const_t<SourceDerived>;
        if (!source) {
            return nullptr;
        }
        if (source->isView()) {
            return source;
        }

        auto shared_storage = source->_storage.getSharedOwningStorage();
        if (!shared_storage) {
            return source->template _materializeAs<Derived>();
        }

        auto view_storage = ViewRaggedStorage<TData>{std::move(shared_storage)};
        view_storage.setAllIndices();

        auto result = std::make_shared<Derived>();
        result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
        result->_time_frame = source->_time_frame;
        result->_image_size = source->_image_size;
        result->_updateStorageCache();
        return result;
    }

    /**
     * @brief Create an $O(1)$ zero-copy Copy-on-Write view sharing @p source's storage while
     *        binding @p time_frame (e.g., for clock-perturbation overlays without copying geometry).
     */
    template<typename SourceDerived>
        requires std::derived_from<std::remove_const_t<SourceDerived>, RaggedTimeSeries<TData>> &&
                 std::default_initializable<std::remove_const_t<SourceDerived>>
    [[nodiscard]] static std::shared_ptr<std::remove_const_t<SourceDerived>> withTimeFrame(
            std::shared_ptr<SourceDerived> const & source,
            std::shared_ptr<TimeFrame> time_frame) {
        using Derived = std::remove_const_t<SourceDerived>;
        if (!source) {
            return nullptr;
        }

        if (source->isView()) {
            auto result = std::make_shared<Derived>();
            result->_storage = source->_storage;
            result->_time_frame = std::move(time_frame);
            result->_image_size = source->_image_size;
            result->_updateStorageCache();
            return result;
        }

        auto shared_storage = source->_storage.getSharedOwningStorage();
        if (!shared_storage) {
            auto result = source->template _materializeAs<Derived>();
            result->_time_frame = std::move(time_frame);
            return result;
        }

        auto view_storage = ViewRaggedStorage<TData>{std::move(shared_storage)};
        view_storage.setAllIndices();

        auto result = std::make_shared<Derived>();
        result->_storage = RaggedStorageWrapper<TData>{std::move(view_storage)};
        result->_time_frame = std::move(time_frame);
        result->_image_size = source->_image_size;
        result->_updateStorageCache();
        return result;
    }

    // ========== Lazy Transform Factory Methods ==========

    /**
     * @brief Create RaggedTimeSeries from a lazy view
     * 
     * Creates a RaggedTimeSeries that computes values on-demand from a ranges view.
     * The view must be a random-access range that yields tuples compatible with 
     * (TimeFrameIndex, EntityId, TData) or (TimeFrameIndex, EntityId, TData const&).
     * No intermediate data is materialized - values are computed when accessed.
     * 
     * This enables efficient transform pipelines without intermediate allocations:
     * @code
     * // Skeletonization without materializing intermediate results
     * auto transformed_view = mask_data.flattened_data()
     *     | std::views::transform([](auto tuple) {
     *         auto const& [time, eid, mask_ref] = tuple;
     *         return std::make_tuple(time, eid, skeletonize(mask_ref.get()));
     *     });
     * 
     * auto lazy_skeleton = RaggedTimeSeries<Line2D>::createFromView(
     *     transformed_view, 
     *     mask_data.getTimeFrame(),
     *     mask_data.getImageSize()
     * );
     * 
     * // Access computes skeletonization on-demand
     * auto skeleton = lazy_skeleton->getData(0);
     * @endcode
     * 
     * @tparam Derived Concrete series type to construct (defaults to RaggedTimeSeries<TData>)
     * @tparam ViewType Random-access range type
     * @param view Random-access range view yielding (TimeFrameIndex, EntityId, TData) tuples
     * @param time_frame Shared time frame (reuse from base series for efficiency)
     * @param image_size Optional image size metadata
     * @return std::shared_ptr<Derived> Lazy ragged time series
     * 
     * @note The view must remain valid for the lifetime of the returned RaggedTimeSeries.
     *       Capture by value in lambdas or ensure base series outlives the lazy series.
     * @note For materialized (eager) storage, call .materialize() on the result
     * 
     * @see materialize() to convert lazy storage to owning storage
     * @see flattened_data() to get a view over an existing RaggedTimeSeries
     */
    template<typename Derived = RaggedTimeSeries<TData>, std::ranges::random_access_range ViewType>
        requires std::is_base_of_v<RaggedTimeSeries<TData>, Derived>
    [[nodiscard]] static std::shared_ptr<Derived> createFromView(
            ViewType view,
            std::shared_ptr<TimeFrame> time_frame,
            ImageSize image_size = ImageSize{}) {
        size_t num_elements = std::ranges::size(view);

        // Create lazy storage
        auto lazy_storage = LazyRaggedStorage<TData, ViewType>(std::move(view), num_elements);
        RaggedStorageWrapper<TData> storage_wrapper(std::move(lazy_storage));

        // Create the result using the wrapper
        auto result = std::make_shared<Derived>();
        result->_storage = std::move(storage_wrapper);
        result->_time_frame = std::move(time_frame);
        result->_image_size = image_size;
        result->_updateStorageCache();

        return result;
    }

    // ========== Time Frame ==========
    /**
     * @brief Set the time frame for this data structure
     * 
     * @param time_frame Shared pointer to the TimeFrame to associate with this data
     */
    void setTimeFrame(std::shared_ptr<TimeFrame> time_frame) {
        _time_frame = std::move(time_frame);
    }

    /**
     * @brief Get the current time frame
     * 
     * @return Shared pointer to the associated TimeFrame, or nullptr if none is set
     */
    [[nodiscard]] std::shared_ptr<TimeFrame> getTimeFrame() const {
        return _time_frame;
    }

    // ========== Image Size ==========
    /**
     * @brief Get the image size associated with this data
     * 
     * @return The current ImageSize
     */
    [[nodiscard]] ImageSize getImageSize() const {
        return _image_size;
    }

    /**
     * @brief Set the image size for this data
     *
     * Bumps the container's monotonic `version()` when @p image_size differs from
     * the current image size; setting the existing image size is a no-op.
     *
     * @param image_size The ImageSize to set
     */
    void setImageSize(ImageSize const & image_size) {
        if (_image_size == image_size) {
            return;
        }
        _image_size = image_size;
        _identity.bumpVersion();
    }

    /**
     * @brief Monotonically increasing 1-based revision counter incremented on every mutation of this series.
     *
     * @note Starts at 1 on newly constructed series (`0` is reserved for invalid/uninitialized
     *       version slots). Unchanged by no-op mutations.
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

    /**
     * @brief Return the `ContainerEntity` ID assigned to this series (`EntityId{0}` if unbound).
     */
    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    /**
     * @brief Access the embedded `ContainerIdentity` for this series.
     */
    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    // ========== Identity Context ==========
    /**
     * @brief Set identity context for automatic EntityId maintenance.
     * 
     * Registers (or binds to) the `ContainerEntity` for @p data_key in @p registry so all
     * owned entries receive `ContainerEntity`-owned `EntityId`s without caching strings.
     * 
     * @param data_key String key identifying this container in the EntityRegistry
     * @param registry Pointer to the EntityRegistry (`nullptr` unbinds)
     */
    void setIdentityContext(std::string const & data_key, EntityRegistry * registry) {
        if (registry == nullptr) {
            _identity.unbindPreservingVersion();
            return;
        }
        EntityId const clock_id = _time_frame ? _time_frame->containerId() : EntityId{0};
        EntityId const cid = registry->registerContainer(
                data_key,
                getDmDataType(),
                clock_id,
                NotifyObservers::No,
                _identity.edit_version);
        bindContainerIdentityToRawRegistry(_identity, registry, cid, false);
    }

    /**
     * @brief Bind directly to a `ContainerEntity` slot in `EntityRegistry`.
     */
    void bindContainerIdentity(std::shared_ptr<EntityRegistry> const & registry,
                               EntityId container_id,
                               std::uint32_t synced_version = 0U) noexcept {
        bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
    }

    /**
     * @brief Single-lock fresh container registration probe + batch element `EntityId` assignment
     *        for `DataManager::writeData()`.
     *
     * @see FreshContainerBindRequest
     * @see EntityRegistry::tryRegisterFreshContainer
     */
    [[nodiscard]] FreshContainerBindResult tryBindFreshContainer(
            std::shared_ptr<EntityRegistry> const & registry,
            FreshContainerBindRequest const & request) {
        if (!registry) {
            return {};
        }

        EntityId const preview_cid =
                (_identity.owns_detached_preview_slot && _identity.container_id.isValid())
                        ? _identity.container_id
                        : EntityId{0};

        if (_storage.empty() || !isStorageContiguous()) {
            FreshContainerBindResult const res = registry->tryRegisterFreshContainer(
                    request,
                    getDmDataType(),
                    _identity.edit_version,
                    preview_cid,
                    false,
                    getEntityKind(),
                    {},
                    NotifyObservers::No);
            if (res.status == FreshContainerBindStatus::RegisteredFresh) {
                bindContainerIdentityToRegistry(
                        _identity, registry, res.container_id, false, res.synced_version);
            }
            return res;
        }

        _invalidateStorageCache();
        auto * owning = _storage.template tryGet<OwningRaggedStorage<TData>>();
        assert(owning != nullptr);
        std::uint32_t const target_version = _identity.edit_version + 1U;
        FreshContainerBindResult res{};
        bool const registered = owning->tryRebuildEntityIdsBatch(
                [&](std::span<TimeFrameIndex const> /*times*/, std::span<EntityId> out_ids) {
                    res = registry->tryRegisterFreshContainer(
                            request,
                            getDmDataType(),
                            target_version,
                            preview_cid,
                            true,
                            getEntityKind(),
                            out_ids,
                            NotifyObservers::No);
                    return res.status == FreshContainerBindStatus::RegisteredFresh;
                });
        _updateStorageCache();
        if (registered) {
            bindContainerIdentityToRegistry(
                    _identity, registry, res.container_id, false, res.synced_version);
        }
        return res;
    }

    /**
     * @brief Assign pre-computed Mode 2 (`InPlaceRevision`) element `EntityId`s and bind
     *        this container to @p container_id at @p synced_version without payload copies.
     */
    void assignRevisionEntityIds(std::shared_ptr<EntityRegistry> const & registry,
                                 EntityId container_id,
                                 std::uint32_t synced_version,
                                 std::span<EntityId const> assigned_ids) {
        _ensureOwningStorage();
        _invalidateStorageCache();
        auto * owning = _storage.template tryGet<OwningRaggedStorage<TData>>();
        assert(owning != nullptr);
        assert(assigned_ids.size() == owning->size());
        owning->setEntityIdsInPlace(assigned_ids);
        _updateStorageCache();
        bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
    }

    [[nodiscard]] std::span<TimeFrameIndex const> owningGroupedTimesSpan() const noexcept {
        if (auto const * owning = _storage.tryGetOwning()) {
            return owning->timesSpan();
        }
        return {};
    }

    [[nodiscard]] std::span<EntityId const> owningEntityIdsSpan() const noexcept {
        if (auto const * owning = _storage.tryGetOwning()) {
            return owning->entityIdsSpan();
        }
        return {};
    }

    /**
     * @brief Atomically register this container and batch-assign all owned element `EntityId`s
     *        under a single `EntityRegistry` mutex lock (`DataManager::setData` fast path).
     */
    EntityId bindAndRebuildEntityIds(std::string_view data_key,
                                     std::shared_ptr<EntityRegistry> const & registry,
                                     EntityId clock_entity_id) {
        if (!registry) {
            _identity.unbindPreservingVersion();
            return EntityId{0};
        }

        if (_storage.empty() || !isStorageContiguous()) {
            EntityId const cid = registry->registerContainer(
                    data_key,
                    getDmDataType(),
                    clock_entity_id,
                    NotifyObservers::No,
                    _identity.edit_version);
            bindContainerIdentityToRegistry(_identity, registry, cid, false);
            return cid;
        }

        _invalidateStorageCache();
        auto * owning = _storage.template tryGet<OwningRaggedStorage<TData>>();
        assert(owning != nullptr);
        ++_identity.edit_version;
        EntityId cid{0};
        owning->rebuildEntityIdsBatch(
                [&](std::span<TimeFrameIndex const> /*times*/, std::span<EntityId> out_ids) {
                    cid = registry->registerContainerWithElements(
                            data_key,
                            getDmDataType(),
                            clock_entity_id,
                            _identity.edit_version,
                            getEntityKind(),
                            out_ids,
                            NotifyObservers::No);
                });
        _updateStorageCache();
        bindContainerIdentityToRegistry(_identity, registry, cid, false);
        return cid;
    }

    /**
     * @brief Allocate or reuse a single unbound preview `ContainerEntity` (`key == ""`)
     *        for interactive widget previews, automatically cleaned up on destruction if unsaved.
     */
    [[nodiscard]] EntityId bindDetachedPreview(
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId clock_entity_id = EntityId{0}) {
        EntityId const clock_id = clock_entity_id.isValid()
                                          ? clock_entity_id
                                          : (_time_frame ? _time_frame->containerId() : EntityId{0});
        return registerDetachedPreviewContainer(_identity, registry, getDmDataType(), clock_id);
    }

    /**
     * @brief Rebuild EntityIds for all entries using the current identity context.
     * 
     * This method regenerates EntityIds for all data entries across all time frames.
     * If no identity context is set, all EntityIds are reset to EntityId(0).
     * 
     * The EntityKind used depends on the derived class type:
     * - LineData uses EntityKind::LineEntity
     * - MaskData uses EntityKind::MaskEntity
     * - PointData uses EntityKind::PointEntity
     * 
     * @pre Identity context should be set via setIdentityContext or bindContainerIdentity before calling
     * @perf_role RaggedTimeSeries::rebuild_entity_ids
     * @perf_time N
     * @perf_alloc max_bytes_per_elem=400
     */
    void rebuildAllEntityIds() {
        if (_storage.empty()) {
            return;
        }

        LockedEntityRegistry const reg = acquireContainerRegistry(_identity);

        // Fast in-place path for owning storage: leaves _times, _data, and _time_ranges
        // untouched (zero TData payload copies, zero temporary maps, 1 EntityRegistry mutex lock).
        if (_storage.tryGetOwning() != nullptr) {
            _invalidateStorageCache();
            auto * owning = _storage.tryGetMutableOwning();
            assert(owning != nullptr);
            if (reg) {
                owning->rebuildEntityIdsBatch(
                        [&](std::span<TimeFrameIndex const> /*times*/,
                            std::span<EntityId> out_ids) {
                            reg->ensureContainerElementIds(
                                    _identity.container_id, getEntityKind(), out_ids);
                        });
                _identity.bumpVersion();
            } else {
                owning->clearEntityIdsInPlace();
                ++_identity.edit_version;
            }
            _updateStorageCache();
            return;
        }

        // Fallback for non-owning (view/lazy) storage: materialize into owning storage, then batch-assign IDs
        OwningRaggedStorage<TData> new_storage;
        new_storage.reserve(_storage.size());

        for (size_t i = 0; i < _storage.size(); ++i) {
            new_storage.append(_storage.getTime(i), _storage.getData(i), EntityId(0));
        }
        if (reg) {
            new_storage.rebuildEntityIdsBatch(
                    [&](std::span<TimeFrameIndex const> /*times*/,
                        std::span<EntityId> out_ids) {
                        reg->ensureContainerElementIds(
                                _identity.container_id, getEntityKind(), out_ids);
                    });
        }

        _storage = RaggedStorageWrapper<TData>(std::move(new_storage));
        _identity.bumpVersion();
        _updateStorageCache();
    }

    // ========== Common Entity-based Operations ==========

    /**
     * @brief Add a data entry at a specific time with a specific entity ID
     *
     * This method is used internally for move operations to preserve entity IDs.
     * It directly adds an entry without generating a new EntityId.
     *
     * @param time The time to add the data at
     * @param data The data to add
     * @param entity_id The entity ID to assign to the entry
     * @param notify If true, observers will be notified of the change
     */
    void addEntryAtTime(TimeFrameIndex time, TData const & data, EntityId entity_id, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        _invalidateStorageCache();
        _storage.append(time, data, entity_id);
        _identity.bumpVersion();
        _updateStorageCache();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    /**
     * @brief Copy entries with specific EntityIds to another RaggedTimeSeries
     *
     * Copies all entries that match the given EntityIds to the target.
     * Copied entries receive fresh EntityIds when @p target is bound to an `EntityRegistry`.
     *
     * @tparam DerivedTarget The derived class type (LineData, MaskData, or PointData)
     * @param target The target to copy entries to
     * @param entity_ids Set of EntityIds to copy
     * @param notify If Yes, the target will notify its observers after the operation
     * @return The number of entries actually copied
     */
    template<typename DerivedTarget>
    std::size_t copyByEntityIds(DerivedTarget & target,
                                std::unordered_set<EntityId> const & entity_ids,
                                NotifyObservers notify) {
        return _copyByEntityIdsImpl(
                       target, entity_ids, notify, nullptr, nullptr, /*build_receipt=*/false, nullptr)
                .copied_count;
    }

    /**
     * @brief Copy entries matching @p entity_ids (from Owning, View, or Lazy storage without
     *        materializing temporary containers) into @p target and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::CopyReceipt (`0` heap allocations on no-op).
     *
     * When @p src_time_frame and @p dst_time_frame are both non-null and differ, converts each
     * copied entry's timestamp into @p dst_time_frame before insertion.
     *
     * @param out_minted_dst_ids Optional set cleared and populated with fresh non-zero `EntityId`s minted in @p target.
     * @throws std::runtime_error if @p target storage is View or Lazy
     */
    template<typename DerivedTarget>
    [[nodiscard]] Neuralyzer::Entity::Lineage::CopyReceipt copyByEntityIdsWithReceipt(
            DerivedTarget & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            TimeFrame const * src_time_frame = nullptr,
            TimeFrame const * dst_time_frame = nullptr,
            std::unordered_set<EntityId> * out_minted_dst_ids = nullptr) const {
        return _copyByEntityIdsImpl(
                target,
                entity_ids,
                notify,
                src_time_frame,
                dst_time_frame,
                /*build_receipt=*/true,
                out_minted_dst_ids);
    }

    /**
     * @brief Batch-insert `(TimeFrameIndex, TData)` pairs (minting fresh `EntityId`s in one
     *        `EntityRegistry` lock when bound) and return the retained-element `before -> after`
     *        @ref Neuralyzer::Entity::Lineage::PiecewiseRunMap (`std::nullopt` when @p entries is empty).
     *
     * @throws std::runtime_error if storage is View or Lazy
     */
    [[nodiscard]] std::optional<Neuralyzer::Entity::Lineage::PiecewiseRunMap>
    addEntriesWithReceipt(
            std::span<std::pair<TimeFrameIndex, TData> const> entries,
            NotifyObservers notify) {
        auto const * owning_const = _storage.tryGetOwning();
        if (!owning_const || isLazy()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        if (entries.empty()) {
            return std::nullopt;
        }

        std::size_t const n_before = owning_const->size();
        struct StagedAdd {
            TimeFrameIndex time;
            bool is_new_time;
            std::size_t dst_cut;
            TData data;
        };
        std::vector<StagedAdd> staged;
        staged.reserve(entries.size());
        for (auto const & [t, payload]: entries) {
            auto const [blk_start, blk_end] = owning_const->getTimeRange(t);
            bool const is_new_time = (blk_start >= blk_end);
            staged.push_back(StagedAdd{
                    .time = t,
                    .is_new_time = is_new_time,
                    .dst_cut = is_new_time ? n_before : blk_end,
                    .data = payload});
        }

        std::ranges::stable_sort(staged, [](StagedAdd const & a, StagedAdd const & b) {
            if (a.is_new_time != b.is_new_time) {
                return !a.is_new_time;
            }
            if (a.dst_cut != b.dst_cut) {
                return a.dst_cut < b.dst_cut;
            }
            return a.time < b.time;
        });

        std::vector<EntityId> minted_ids(staged.size(), EntityId{0});
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->mintElementIds(_identity.container_id, getEntityKind(), minted_ids);
        }

        _invalidateStorageCache();
        _storage.reserve(n_before + staged.size());
        std::vector<std::size_t> dst_cuts;
        dst_cuts.reserve(staged.size());
        for (std::size_t m = 0U; m < staged.size(); ++m) {
            _storage.append(staged[m].time, std::move(staged[m].data), minted_ids[m]);
            dst_cuts.push_back(staged[m].dst_cut);
        }
        _identity.bumpVersion();
        _updateStorageCache();

        for (std::size_t m = 0U; m < staged.size(); ++m) {
            assert(_storage.getTime(staged[m].dst_cut + m) == staged[m].time);
            assert(_storage.getEntityId(staged[m].dst_cut + m) == minted_ids[m]);
        }

        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
        return Neuralyzer::Entity::Lineage::CopyReceipt::retainedRunsFromSortedInsertCuts(
                n_before, dst_cuts);
    }

    /**
     * @brief Move entries with specific EntityIds to another RaggedTimeSeries
     *
     * Moves all entries that match the given EntityIds to the target.
     * The moved entries will keep the same EntityIds in the target and be removed from source.
     *
     * @tparam DerivedTarget The derived class type (LineData, MaskData, or PointData)
     * @param target The target to move entries to
     * @param entity_ids Set of EntityIds to move
     * @param notify If true, both source and target will notify their observers after the operation
     * @return The number of entries actually moved
     * @perf_role RaggedTimeSeries::bulk_transfer
     * @perf_time N
     * @perf_alloc max_bytes_per_elem=400
     */
    template<typename DerivedTarget>
    std::size_t moveByEntityIds(DerivedTarget & target,
                                std::unordered_set<EntityId> const & entity_ids,
                                NotifyObservers notify) {
        return _moveByEntityIdsImpl(
                       target, entity_ids, notify, /*build_receipt=*/false, nullptr)
                .moved_count;
    }

    /**
     * @brief Move entries matching @p entity_ids into @p target and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::TransferReceipt (`0` heap allocations on no-op).
     *
     * @param out_moved_ids Optional set cleared and populated with non-zero `EntityId`s actually transferred.
     * @throws std::runtime_error if either source or target storage is View or Lazy
     */
    template<typename DerivedTarget>
    [[nodiscard]] Neuralyzer::Entity::Lineage::TransferReceipt moveByEntityIdsWithReceipt(
            DerivedTarget & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            std::unordered_set<EntityId> * out_moved_ids = nullptr) {
        return _moveByEntityIdsImpl(
                target, entity_ids, notify, /*build_receipt=*/true, out_moved_ids);
    }

    /**
     * @brief Move entries with specific EntityIds to another RaggedTimeSeries at explicit target timestamps
     *
     * Supports cross-clock transfers (with converted destination timestamps) and exact-timestamp
     * undo restoration without deep-copying TData payloads while preserving EntityIds.
     *
     * @tparam DerivedTarget The derived class type (LineData, MaskData, or PointData)
     * @param target The target series to move entries to
     * @param target_times_by_id Map from EntityId to destination TimeFrameIndex in @p target
     * @param notify If Yes, both source and target notify their observers after the operation
     * @return The number of entries actually moved
     */
    template<typename DerivedTarget>
    std::size_t moveByEntityIdsAtTimes(
            DerivedTarget & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify) {
        return _moveByEntityIdsAtTimesImpl(
                       target, target_times_by_id, notify, /*build_receipt=*/false, nullptr)
                .moved_count;
    }

    /**
     * @brief Move entries to @p target at explicit per-entity timestamps and return a zero-snapshot
     *        @ref Neuralyzer::Entity::Lineage::TransferReceipt (`0` heap allocations on no-op).
     *
     * @param out_moved_ids Optional set cleared and populated with non-zero `EntityId`s actually transferred.
     * @throws std::runtime_error if either source or target storage is View or Lazy
     */
    template<typename DerivedTarget>
    [[nodiscard]] Neuralyzer::Entity::Lineage::TransferReceipt moveByEntityIdsAtTimesWithReceipt(
            DerivedTarget & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify,
            std::unordered_set<EntityId> * out_moved_ids = nullptr) {
        return _moveByEntityIdsAtTimesImpl(
                target, target_times_by_id, notify, /*build_receipt=*/true, out_moved_ids);
    }

    /**
     * @brief Merge all entries from this series into the target with per-time overwrite
     *
     * For every time present in the source, any existing target entries at that time
     * are removed and replaced with the source entries. Times present only in the
     * target are left unchanged. Source EntityIds are preserved in the target.
     * The source is not modified.
     *
     * Cross-time removal via @c clearByEntityIds applies only to registered
     * EntityIds (non-sentinel). @c EntityId(0) is treated as anonymous and is not
     * used for global identity cleanup.
     *
     * @pre @p target must not be the same object as @c *this
     * @pre @c getTimeFrame() and @c target.getTimeFrame() must be non-null and refer to
     *      the same @c TimeFrame object (@c shared_ptr identity)
     * @post For every @c t in @c getTimesWithData(), target content at @c t equals
     *       source content at @c t (same data and EntityIds)
     * @post Times present only in the target are unchanged
     * @post The source is unchanged
     *
     * @tparam DerivedTarget The derived class type (LineData, MaskData, or PointData)
     * @param target The target to merge into
     * @param notify If true, the target will notify its observers after the operation
     * @return Number of entries copied on success; @c std::nullopt on precondition violation
     */
    template<typename DerivedTarget>
    [[nodiscard]] std::optional<std::size_t>
    mergeOverwriteTo(DerivedTarget & target, NotifyObservers notify) const {
        if (&target == this) {
            return std::nullopt;
        }

        auto const source_time_frame = getTimeFrame();
        auto const target_time_frame = target.getTimeFrame();
        assert(source_time_frame != nullptr &&
               "mergeOverwriteTo: source TimeFrame must not be null");
        assert(target_time_frame != nullptr &&
               "mergeOverwriteTo: target TimeFrame must not be null");
        if (!source_time_frame || !target_time_frame ||
            source_time_frame != target_time_frame) {
            return std::nullopt;
        }

        RaggedTimeSeries<TData> & target_base = target;
        target_base._ensureOwningStorage();

        std::vector<std::tuple<TimeFrameIndex, TData, EntityId>> all_entries;
        all_entries.reserve(_storage.size());
        std::unordered_set<EntityId> source_entity_ids;
        source_entity_ids.reserve(_storage.size());

        for (size_t i = 0; i < _storage.size(); ++i) {
            EntityId const entity_id = _storage.getEntityId(i);
            source_entity_ids.insert(entity_id);
            all_entries.emplace_back(_storage.getTime(i), _storage.getData(i), entity_id);
        }

        if (all_entries.empty()) {
            return std::size_t{0};
        }

        std::unordered_set<EntityId> registered_source_entity_ids;
        registered_source_entity_ids.reserve(source_entity_ids.size());
        for (EntityId const entity_id: source_entity_ids) {
            if (entity_id != EntityId(0)) {
                registered_source_entity_ids.insert(entity_id);
            }
        }

        // Evict cross-time colliding EntityIds from target without tombstoning them,
        // because those exact EntityIds survive in target via _appendPreservedEntries below.
        LockedEntityRegistry const dst_reg = acquireContainerRegistry(target_base._identity);
        if (!registered_source_entity_ids.empty()) {
            target_base._invalidateStorageCache();
            target_base._storage.removeByEntityIds(registered_source_entity_ids);
            target_base._updateStorageCache();
        }

        std::vector<TimeFrameIndex> source_times;
        source_times.reserve(_storage.getTimeCount());
        for (TimeFrameIndex const time: getTimesWithData()) {
            source_times.push_back(time);
        }

        std::vector<EntityId> overwritten_ids;
        target_base._invalidateStorageCache();
        for (TimeFrameIndex const time: source_times) {
            if (dst_reg) {
                auto const [start, end] = target_base._storage.getTimeRange(time);
                for (size_t idx = start; idx < end; ++idx) {
                    EntityId const old_eid = target_base._storage.getEntityId(idx);
                    if (old_eid != EntityId(0) && !registered_source_entity_ids.contains(old_eid)) {
                        overwritten_ids.push_back(old_eid);
                    }
                }
            }
            target_base._storage.removeAtTime(time);
        }
        if (dst_reg && !overwritten_ids.empty()) {
            dst_reg->markDeletedBatch(overwritten_ids, NotifyObservers::No);
        }
        target_base._updateStorageCache();

        std::size_t const merged_count = all_entries.size();
        target_base._appendPreservedEntries(std::move(all_entries), notify);
        return merged_count;
    }

    // ========== Entity Lookup Methods ==========

    /**
     * @brief Find the data associated with a specific EntityId.
     * 
     * This method provides reverse lookup from EntityId to the actual data,
     * supporting group-based visualization workflows.
     * 
     * @param entity_id The EntityId to look up
     * @return Optional containing a const reference to the data if found, std::nullopt otherwise
     */
    [[nodiscard]] std::optional<std::reference_wrapper<TData const>> getDataByEntityId(EntityId entity_id) const {
        // Use O(1) storage lookup instead of registry-based lookup
        auto idx_opt = _storage.findByEntityId(entity_id);
        if (!idx_opt.has_value()) {
            return std::nullopt;
        }
        return std::cref(_storage.getData(*idx_opt));
    }

    /**
     * @brief Find the time frame index for a specific EntityId.
     * 
     * Returns the time frame associated with the given EntityId.
     * 
     * @param entity_id The EntityId to look up
     * @return Optional containing the TimeFrameIndex if found, std::nullopt otherwise
     */
    [[nodiscard]] std::optional<TimeFrameIndex> getTimeByEntityId(EntityId entity_id) const {
        // Use O(1) storage lookup instead of registry-based lookup
        auto idx_opt = _storage.findByEntityId(entity_id);
        if (!idx_opt.has_value()) {
            return std::nullopt;
        }
        return _storage.getTime(*idx_opt);
    }

    /**
     * @brief Resolve the internal storage `TimeFrameIndex` for @p entity_id if present in this container.
     *
     * Unified discrete-container lookup entry point paired with
     * `DigitalEventSeries::findTimeByEntityId` and `DigitalIntervalSeries::findStartTimeByEntityId`.
     *
     * @param entity_id Element `EntityId` to look up (`EntityId{0}` always returns `std::nullopt`).
     * @return Owning frame's `TimeFrameIndex` if @p entity_id is live in this container, `std::nullopt` otherwise.
     */
    [[nodiscard]] std::optional<TimeFrameIndex> findTimeByEntityId(EntityId entity_id) const {
        return getTimeByEntityId(entity_id);
    }

    /**
     * @brief Get all data that match the given EntityIds as a lazy view.
     * 
     * This method returns a lazy range that performs O(1) lookups for each EntityId
     * on iteration. Only found entities are yielded.
     * 
     * @param entity_ids Span of EntityIds to look up
     * @return A lazy view yielding (EntityId, TData const&) pairs for found entities
     * 
     * @note The returned view is lazy - lookups happen during iteration.
     *       The span must remain valid for the lifetime of the view.
     */
    [[nodiscard]] auto getDataByEntityIds(std::span<EntityId const> entity_ids) const {
        return entity_ids | std::views::transform([this](EntityId eid) {
                   return std::pair{eid, _storage.findByEntityId(eid)};
               }) |
               std::views::filter([](auto const & pair) {
                   return pair.second.has_value();
               }) |
               std::views::transform([this](auto const & pair) {
                   return std::pair{pair.first, std::cref(_storage.getData(*pair.second))};
               });
    }

    /**
     * @brief Get all data that match the given EntityIds (vector overload).
     * 
     * Convenience overload that accepts a vector of EntityIds.
     * 
     * @param entity_ids Vector of EntityIds to look up
     * @return A lazy view yielding (EntityId, TData const&) pairs for found entities
     */
    [[nodiscard]] auto getDataByEntityIds(std::vector<EntityId> const & entity_ids) const {
        return getDataByEntityIds(std::span<EntityId const>(entity_ids));
    }

    // ========== Mutable Data Access ==========

    /**
     * @brief Type alias for modification handle
     * 
     * This provides a unified type for RAII-style modification handles.
     * Derived classes can use this or define their own aliases for convenience.
     */
    using DataModifier = ModificationHandle<TData>;

    /**
     * @brief Get a mutable handle to data by EntityId.
     *
     * This method returns an RAII-style handle. The handle provides
     * pointer-like access to the underlying TData (Line2D, Mask2D, Point2D<float>).
     *
     * When the handle is destroyed (goes out of scope), the observers will be
     * automatically notified if requested.
     *
     * @param entity_id The EntityId to look up
     * @param notify Whether to notify observers when the handle is destroyed
     * @return Optional containing a DataModifier handle if found, std::nullopt otherwise
     */
    [[nodiscard]] std::optional<DataModifier> getMutableData(EntityId entity_id, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot getMutableData on view or lazy storage");
        }
        // Check existence before CoW detach so missing EntityIds perform zero clones
        auto idx_opt = _storage.findByEntityId(entity_id);
        if (!idx_opt.has_value()) {
            return std::nullopt;
        }

        _invalidateStorageCache();
        TData & data_ref = _storage.getMutableData(*idx_opt);
        _updateStorageCache();

        return DataModifier(data_ref, [this, entity_id, notify]() {
            this->_identity.bumpVersion();
            if (entity_id != EntityId(0)) {
                if (LockedEntityRegistry const reg = acquireContainerRegistry(this->_identity)) {
                    reg->bumpVersion(entity_id);
                }
            }
            if (notify == NotifyObservers::Yes) {
                this->notifyObservers();
            }
        });
    }

    /**
     * @brief Clear data by its EntityId
     * 
     * Removes the data entry associated with the given EntityId from the time series.
     * If this results in an empty time frame, the time frame is also removed.
     * 
     * @param entity_id The EntityId of the data to clear
     * @param notify Whether to notify observers after the operation
     * @return true if the data was found and cleared, false otherwise
     */
    bool clearByEntityId(EntityId entity_id, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot clear entries from view or lazy storage");
        }
        if (entity_id == EntityId(0)) {
            return false;
        }
        LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
        if (reg && !_storage.findByEntityId(entity_id).has_value()) {
            return false;
        }
        _invalidateStorageCache();
        bool const removed = _storage.removeByEntityId(entity_id);
        _updateStorageCache();
        if (removed) {
            _identity.bumpVersion();
            if (reg) {
                reg->markDeleted(entity_id);
            }
            if (notify == NotifyObservers::Yes) {
                notifyObservers();
            }
        }
        return removed;
    }

    /**
     * @brief Clear multiple data entries by their EntityIds in a single pass
     *
     * Bulk removal is O(n + k) total, far more efficient than calling
     * clearByEntityId() k times which would be O(n * k).
     *
     * @param entity_ids Set of EntityIds to remove
     * @param notify Whether to notify observers after the operation
     * @return Number of entries actually removed
     */
    size_t clearByEntityIds(std::unordered_set<EntityId> const & entity_ids, NotifyObservers notify) {
        return _clearByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/false).removed_count;
    }

    /**
     * @brief Remove all entries matching @p entity_ids in a single $O(N)$ compaction pass and
     *        return a @ref Neuralyzer::Entity::Lineage::RemovalReceipt (`0` heap allocations on no-op).
     *
     * @throws std::runtime_error if storage is View or Lazy
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::RemovalReceipt
    clearByEntityIdsWithReceipt(
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify) {
        return _clearByEntityIdsImpl(entity_ids, notify, /*build_receipt=*/true);
    }

    /**
     * @brief Clear all entries in $O(1)$ without cloning shared CoW buffers when views are live.
     */
    void clearAll(NotifyObservers notify = NotifyObservers::Yes) {
        auto const * owning_const = _storage.tryGetOwning();
        if (!owning_const) {
            throw std::runtime_error("Cannot clear view or lazy storage");
        }
        if (owning_const->empty()) {
            return;
        }
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            reg->markDeletedBatch(owning_const->entityIdsSpan(), NotifyObservers::No);
        }
        _invalidateStorageCache();
        _storage.clear();
        _identity.bumpVersion();
        _updateStorageCache();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    /**
     * @brief Clear all data at a specific time with timeframe conversion
     * 
     * Removes all data entries at the specified time. If the time is from a different
     * timeframe, it will be converted to this data's timeframe first.
     * 
     * @param time_index_and_frame The time and timeframe to clear at
     * @param notify Whether to notify observers after the operation
     * @return true if data was found and cleared, false otherwise
     */
    bool clearAtTime(TimeIndexAndFrame const & time_index_and_frame, NotifyObservers notify) {
        TimeFrameIndex const converted_time = convert_time_index(time_index_and_frame.index,
                                                                 time_index_and_frame.time_frame,
                                                                 _time_frame.get());
        return _clearAtTime(converted_time, notify);
    }

    /**
     * @brief Clear all entries at @p time_index_and_frame and return a
     *        @ref Neuralyzer::Entity::Lineage::RemovalReceipt (`0` heap allocations when the frame is empty).
     *
     * @throws std::runtime_error if storage is View or Lazy
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::RemovalReceipt
    clearAtTimeWithReceipt(TimeIndexAndFrame const & time_index_and_frame, NotifyObservers notify) {
        TimeFrameIndex const converted_time = convert_time_index(time_index_and_frame.index,
                                                                 time_index_and_frame.time_frame,
                                                                 _time_frame.get());
        return _clearAtTimeImpl(converted_time, notify, /*build_receipt=*/true);
    }

    // ========== Add Data Methods ==========

    /**
     * @brief Add data at a specific time (by copying).
     *
     * This overload is called when you pass an existing lvalue (e.g., a named variable).
     * It will create a copy of the data.
     * 
     * @param time The time to add the data at
     * @param data The data to add (will be copied)
     * @param notify Whether to notify observers after the operation
     * @return Entity id assigned to the new entry, or EntityId(0) when no identity registry is set
     */
    EntityId addAtTime(TimeFrameIndex time, TData const & data, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        EntityId entity_id = EntityId(0);
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            entity_id = reg->mintElementId(_identity.container_id, getEntityKind());
        }

        _invalidateStorageCache();
        _storage.append(time, data, entity_id);
        _identity.bumpVersion();
        _updateStorageCache();

        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }

        return entity_id;
    }

    /**
     * @brief Add data at a specific time with timeframe conversion (by copying).
     * 
     * @param time_index_and_frame The time and timeframe to add at
     * @param data The data to add (will be copied)
     * @param notify Whether to notify observers after the operation
     * @return Entity id assigned to the new entry, or EntityId(0) when no identity registry is set
     */
    EntityId addAtTime(TimeIndexAndFrame const & time_index_and_frame, TData const & data, NotifyObservers notify) {
        TimeFrameIndex const converted_time = convert_time_index(time_index_and_frame.index,
                                                                 time_index_and_frame.time_frame,
                                                                 _time_frame.get());
        return addAtTime(converted_time, data, notify);
    }

    /**
     * @brief Add data at a specific time (by moving).
     *
     * This overload is called when you pass an rvalue (e.g., a temporary object
     * or the result of std::move()). It will move the data, avoiding a copy.
     * 
     * @param time The time to add the data at
     * @param data The data to add (will be moved)
     * @param notify Whether to notify observers after the operation
     * @return Entity id assigned to the new entry, or EntityId(0) when no identity registry is set
     */
    EntityId addAtTime(TimeFrameIndex time, TData && data, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        EntityId entity_id = EntityId(0);
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            entity_id = reg->mintElementId(_identity.container_id, getEntityKind());
        }

        _invalidateStorageCache();
        _storage.append(time, std::move(data), entity_id);
        _identity.bumpVersion();
        _updateStorageCache();

        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }

        return entity_id;
    }

    /**
     * @brief Add data at a specific time with timeframe conversion (by moving).
     * 
     * @param time_index_and_frame The time and timeframe to add at
     * @param data The data to add (will be moved)
     * @param notify Whether to notify observers after the operation
     * @return Entity id assigned to the new entry, or EntityId(0) when no identity registry is set
     */
    EntityId addAtTime(TimeIndexAndFrame const & time_index_and_frame, TData && data, NotifyObservers notify) {
        TimeFrameIndex const converted_time = convert_time_index(time_index_and_frame.index,
                                                                 time_index_and_frame.time_frame,
                                                                 _time_frame.get());
        return addAtTime(converted_time, std::move(data), notify);
    }

    /**
     * @brief Construct a data entry in-place at a specific time.
     *
     * This method perfectly forwards its arguments to the
     * constructor of the TData (e.g., Line2D, Mask2D, Point2D<float>) object.
     * This is the most efficient way to add new data.
     *
     * @tparam TDataArgs The types of arguments for TData's constructor
     * @param time The time to add the data at
     * @param args The arguments to forward to TData's constructor
     */
    template<typename... TDataArgs>
    void emplaceAtTime(TimeFrameIndex time, TDataArgs &&... args) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        EntityId entity_id = EntityId(0);
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity)) {
            entity_id = reg->mintElementId(_identity.container_id, getEntityKind());
        }

        _invalidateStorageCache();
        // Construct TData in-place then append
        _storage.append(time, TData(std::forward<TDataArgs>(args)...), entity_id);
        _identity.bumpVersion();
        _updateStorageCache();
    }

    /**
     * @brief Add a batch of data at a specific time by copying them.
     *
     * Appends the data entries to any already existing at that time.
     * 
     * @param time The time to add the data at
     * @param data_to_add Vector of data to add (will be copied)
     * @param notify Whether to notify observers after the operation
     * @perf_role RaggedTimeSeries::monotonic_append
     * @perf_time NlgN
     * @perf_alloc linear_bytes linear_transfers
     */
    void addAtTime(TimeFrameIndex time, std::vector<TData> const & data_to_add, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        if (data_to_add.empty()) {
            return;
        }

        LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
        std::array<EntityId, 16> small_ids{};
        std::vector<EntityId> large_ids;
        std::span<EntityId> batch_ids;
        if (reg) {
            if (data_to_add.size() <= small_ids.size()) {
                batch_ids = std::span<EntityId>{small_ids.data(), data_to_add.size()};
            } else {
                large_ids.resize(data_to_add.size(), EntityId(0));
                batch_ids = std::span<EntityId>{large_ids};
            }
            reg->mintElementIds(_identity.container_id, getEntityKind(), batch_ids);
        }

        _invalidateStorageCache();
        for (size_t i = 0; i < data_to_add.size(); ++i) {
            EntityId const entity_id = reg ? batch_ids[i] : EntityId(0);
            _storage.append(time, data_to_add[i], entity_id);
        }
        _identity.bumpVersion();
        _updateStorageCache();

        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    /**
     * @brief Add a batch of data at a specific time by moving them.
     *
     * Appends the data entries to any already existing at that time.
     * The input vector will be left in a state with "empty" data entries.
     * 
     * @param time The time to add the data at
     * @param data_to_add Vector of data to add (will be moved)
     * @param notify Whether to notify observers after the operation
     */
    void addAtTime(TimeFrameIndex time, std::vector<TData> && data_to_add, NotifyObservers notify) {
        if (!isStorageContiguous()) {
            throw std::runtime_error("Cannot add entries to view or lazy storage");
        }
        if (data_to_add.empty()) {
            return;
        }

        LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
        std::array<EntityId, 16> small_ids{};
        std::vector<EntityId> large_ids;
        std::span<EntityId> batch_ids;
        if (reg) {
            if (data_to_add.size() <= small_ids.size()) {
                batch_ids = std::span<EntityId>{small_ids.data(), data_to_add.size()};
            } else {
                large_ids.resize(data_to_add.size(), EntityId(0));
                batch_ids = std::span<EntityId>{large_ids};
            }
            reg->mintElementIds(_identity.container_id, getEntityKind(), batch_ids);
        }

        _invalidateStorageCache();
        for (size_t i = 0; i < data_to_add.size(); ++i) {
            EntityId const entity_id = reg ? batch_ids[i] : EntityId(0);
            _storage.append(time, std::move(data_to_add[i]), entity_id);
        }
        _identity.bumpVersion();
        _updateStorageCache();

        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    // ========== Data Access Methods ==========

    /**
     * @brief Get the number of distinct time frames with data
     * 
     * @return The count of time frames containing at least one entry
     */
    [[nodiscard]] std::size_t getTimeCount() const {
        return _storage.getTimeCount();
    }

    /**
     * @brief Get the maximum number of entries at any single time frame
     * 
     * Scans all time frames and returns the size of the largest vector of entries.
     * This represents the maximum "width" of the ragged array structure.
     * 
     * @return The maximum number of entries at any time, or 0 if no data exists
     */
    [[nodiscard]] std::size_t getMaxEntriesAtAnyTime() const {
        std::size_t max_entries = 0;
        for (auto const & [time, range]: _storage.timeRanges()) {
            size_t const count = range.second - range.first;
            max_entries = std::max(max_entries, count);
        }
        return max_entries;
    }

    /**
     * @brief Get the total number of entries across all time frames
     * 
     * Sums the number of entries at each time frame to get the total count
     * of all data entries in this time series.
     * 
     * @return The total count of all entries
     */
    [[nodiscard]] std::size_t getTotalEntryCount() const {
        return _storage.size();
    }

    /**
     * @brief Get all times with data
     * 
     * Returns a view over the keys of the data map for zero-copy iteration.
     * 
     * @return A view of TimeFrameIndex keys
     */
    [[nodiscard]] auto getTimesWithData() const {
        return _storage.timeRanges() | std::views::keys;
    }

    // ========== Time-based Getters ==========

public:
    /**
     * @brief Return a lazy view of data entries at a specific time index.
     *
     * @perf_role RaggedTimeSeries::steady_query
     * @perf_time NlgN
     * @perf_alloc zero
     */
    [[nodiscard]] auto getAtTime(TimeFrameIndex time) const {
        auto [start, end] = _storage.getTimeRange(time);
        return std::views::iota(start, end) | std::views::transform([this](size_t idx) -> TData const & {
                   return _storage.getData(idx);
               });
    }

    [[nodiscard]] auto getAtTime(TimeFrameIndex time, TimeFrame const & source_timeframe) const {
        TimeFrameIndex const converted_time = convert_time_index(time,
                                                                 &source_timeframe,
                                                                 _time_frame.get());
        return getAtTime(converted_time);
    }

    [[nodiscard]] auto getAtTime(TimeIndexAndFrame const & time_index_and_frame) const {
        TimeFrameIndex const converted_time = convert_time_index(time_index_and_frame.index,
                                                                 time_index_and_frame.time_frame,
                                                                 _time_frame.get());
        return getAtTime(converted_time);
    }

    [[nodiscard]] auto getEntityIdsAtTime(TimeFrameIndex time) const {
        auto [start, end] = _storage.getTimeRange(time);
        return std::views::iota(start, end) | std::views::transform([this](size_t idx) {
                   return _storage.getEntityId(idx);
               });
    }

    [[nodiscard]] auto getEntityIdsAtTime(TimeFrameIndex time, TimeFrame const & source_timeframe) const {
        TimeFrameIndex const converted_time = convert_time_index(time,
                                                                 &source_timeframe,
                                                                 _time_frame.get());
        return getEntityIdsAtTime(converted_time);
    }

    /**
     * @brief Get a filtered view of elements within a TimeFrameInterval
     *
     * Returns a filtered view of (Time, EntityId, TData const&) tuples for times 
     * within the specified interval [start, end] (inclusive).
     * This method provides zero-copy access to the underlying data.
     *
     * @param interval The TimeFrameInterval specifying the range [start, end] (inclusive)
     * @return A zero-copy filtered view of flattened_data() for times within the interval
     */
    [[nodiscard]] auto getElementsInRange(TimeFrameInterval const & interval) const {
        return flattened_data() | std::views::filter([interval](auto const & tuple) {
                   auto const & time = std::get<0>(tuple);
                   return time >= interval.start && time <= interval.end;
               });
    }

    /**
     * @brief Get a filtered view of elements within a TimeFrameInterval with timeframe conversion
     *
     * Converts the time range from the source timeframe to the target timeframe (this data's timeframe)
     * and returns a filtered view of (Time, EntityId, TData const&) tuples for times within the 
     * converted interval range.
     * If the timeframes are the same, no conversion is performed.
     * This method provides zero-copy access to the underlying data.
     *
     * @param interval The TimeFrameInterval in the source timeframe specifying the range [start, end] (inclusive)
     * @param source_timeframe The timeframe that the interval is expressed in
     * @return A zero-copy filtered view of flattened_data() for times within the converted interval
     */
    [[nodiscard]] auto getElementsInRange(TimeFrameInterval const & interval,
                                          TimeFrame const & source_timeframe) const {
        // If the timeframes are the same object, no conversion is needed
        if (&source_timeframe == _time_frame.get()) {
            return getElementsInRange(interval);
        }

        // If either timeframe is null, fall back to original behavior
        if (!_time_frame) {
            return getElementsInRange(interval);
        }

        auto [target_start_index, target_end_index] = convertTimeFrameRange(interval.start,
                                                                            interval.end,
                                                                            source_timeframe,
                                                                            *_time_frame);

        return getElementsInRange(TimeFrameInterval(target_start_index, target_end_index));
    }

    // ========== Ranges & Views ==========

    /**
     * @brief Zero-copy flattened range view of `RaggedElement` handles (`time()`, `data()`, `id()`).
     *
     * Iterates all stored entries in temporal storage order without copying `TData` payloads
     * (`Line2D`, `Mask2D`, `Point2D<float>`). Each yielded `RaggedElement` is a 24-byte
     * trivially copyable handle satisfying `TimeSeriesElement` and `EntityElement`.
     *
     * Usage:
     * ```cpp
     * for (auto const elem : ts.elements()) {
     *     TimeFrameIndex const t = elem.time();
     *     EntityId const id = elem.id();
     *     TData const & data = elem.data();
     * }
     * ```
     *
     * @perf_role RaggedTimeSeries::flat_iteration
     * @perf_time N
     * @perf_alloc zero
     */
    [[nodiscard]] auto elements() const {
        return std::views::iota(size_t{0}, _storage.size()) | std::views::transform([this](size_t idx) {
                   return RaggedElement{
                           _storage.getTime(idx),
                           _storage.getData(idx),
                           _storage.getEntityId(idx)};
               });
    }

    /**
     * @brief Concept-compliant alias for `elements()` yielding zero-copy `RaggedElement` handles.
     */
    [[nodiscard]] auto elementsView() const {
        return elements();
    }

    /**
     * @brief A flattened view of (Time, EntityId, TData) tuples.
     * 
     * Helper that unpacks the data for easier structured binding.
     * 
     * @deprecated Use elementsView() instead for concept-compliant iteration
     */
    [[nodiscard]] auto flattened_data() const {
        return std::views::iota(size_t{0}, _storage.size()) | std::views::transform([this](size_t idx) {
                   return std::make_tuple(
                           _storage.getTime(idx),
                           _storage.getEntityId(idx),
                           std::cref(_storage.getData(idx)));
               });
    }

    /**
     * @brief Create a view of this time series.
     * This works for RaggedTimeSeries and any derived class (like PointData).
     */
    auto view() const;

    // ========== Storage Access ==========

    /**
     * @brief Get the storage cache for fast-path iteration
     * 
     * Returns a cache structure that provides direct pointer access to underlying
     * data when storage is contiguous (owning). For view-based storage, returns
     * an invalid cache.
     * 
     * This is useful for performance-critical code that needs to iterate over
     * all data with minimal overhead:
     * 
     * @code
     * auto cache = ts.getStorageCache();
     * if (cache.isValid()) {
     *     // Fast path: direct pointer access
     *     for (size_t i = 0; i < cache.cache_size; ++i) {
     *         auto time = cache.getTime(i);
     *         auto const& data = cache.getData(i);
     *         // ...
     *     }
     * } else {
     *     // Generic path: zero-copy elements() view
     *     for (auto const elem : ts.elements()) {
     *         auto time = elem.time();
     *         auto const & data = elem.data();
     *         // ...
     *     }
     * }
     * @endcode
     * 
     * @return RaggedStorageCache<TData> with valid pointers if storage is contiguous
     */
    [[nodiscard]] RaggedStorageCache<TData> const & getStorageCache() const {
        _assertCacheCoherent();
        return _cached_storage;
    }

    /**
     * @brief Check if storage is currently using the owning backend
     * 
     * When storage is owning (contiguous), direct pointer access is available
     * via getStorageCache() for zero-overhead iteration.
     * 
     * @return true if storage owns its data (contiguous), false if it's a view
     */
    [[nodiscard]] bool isStorageContiguous() const {
        return _storage.getStorageType() == RaggedStorageType::Owning;
    }

    /**
     * @brief Check if storage is a read-only `ViewRaggedStorage` slice/subset.
     */
    [[nodiscard]] bool isView() const noexcept {
        return _storage.isView();
    }

    /**
     * @brief Check if the underlying storage block is currently shared with any live view.
     */
    [[nodiscard]] bool isStorageShared() const noexcept {
        return _storage.isStorageShared();
    }

    /**
     * @brief Get the underlying storage type
     * 
     * @return RaggedStorageType enum indicating the storage backend
     */
    [[nodiscard]] RaggedStorageType getStorageType() const {
        return _storage.getStorageType();
    }

    /**
     * @brief Check if storage uses lazy evaluation
     * 
     * @return true if storage is lazy (values computed on-demand), false otherwise
     */
    [[nodiscard]] bool isLazy() const {
        return _storage.getStorageType() == RaggedStorageType::Lazy;
    }

    // ========== Materialization ==========

    /**
     * @brief Materialize lazy storage into owning storage
     * 
     * Converts any storage backend (lazy, view, etc.) into contiguous
     * owning storage by evaluating all values and copying them into memory.
     * Useful when:
     * - Random access patterns would cause repeated computation
     * - Downstream operations require mutation
     * - Original data source (base series, captured lambdas) will be destroyed
     * 
     * The resulting series has owning storage with the same data as the source.
     * EntityIds are preserved from the source.
     * 
     * @return std::shared_ptr<RaggedTimeSeries<TData>> New series with owning storage
     * 
     * @note For already-materialized owning storage, this creates a deep copy
     * @note This will evaluate all lazy computations immediately
     * 
     * @example
     * @code
     * auto lazy_masks = MaskData::createFromView(transformed_view, time_frame);
     * // ... do some sequential processing ...
     * 
     * // Materialize before random access-heavy operations
     * auto materialized = lazy_masks->materialize();
     * 
     * // Now random access is efficient and mutations are supported
     * for (int i = 0; i < 1000; ++i) {
     *     auto mask = materialized->getData(random_indices[i]);
     * }
     * @endcode
     */
    [[nodiscard]] std::shared_ptr<RaggedTimeSeries<TData>> materialize() const {
        return _materializeAs<RaggedTimeSeries<TData>>();
    }


protected:
    template<typename Derived>
        requires std::derived_from<Derived, RaggedTimeSeries<TData>> &&
                 std::default_initializable<Derived>
    [[nodiscard]] std::shared_ptr<Derived> _materializeAs() const {
        auto result = std::make_shared<Derived>();
        result->_image_size = _image_size;
        result->setTimeFrame(_time_frame);

        if (!_storage.empty()) {
            result->_invalidateStorageCache();
            result->_storage.reserve(_storage.size());
            for (size_t i = 0; i < _storage.size(); ++i) {
                result->_storage.append(
                        _storage.getTime(i),
                        _storage.getData(i),
                        _storage.getEntityId(i));
            }
            result->_updateStorageCache();
        }
        result->_identity.edit_version = 1U;
        return result;
    }
    [[nodiscard]] static constexpr DM_DataType getDmDataType() {
        if constexpr (std::is_same_v<TData, Line2D>) {
            return DM_DataType::Line;
        } else if constexpr (std::is_same_v<TData, Mask2D>) {
            return DM_DataType::Mask;
        } else if constexpr (std::is_same_v<TData, Point2D<float>>) {
            return DM_DataType::Points;
        } else {
            static_assert(std::is_same_v<TData, Line2D> ||
                                  std::is_same_v<TData, Mask2D> ||
                                  std::is_same_v<TData, Point2D<float>>,
                          "TData must be Line2D, Mask2D, or Point2D<float>");
            return DM_DataType::Unknown;
        }
    }
    /**
     * @brief Get the EntityKind for this data type.
     * 
     * This method uses if constexpr to determine the correct EntityKind
     * based on the TData template parameter at compile time.
     * 
     * @return The EntityKind corresponding to TData
     */
    [[nodiscard]] static constexpr EntityKind getEntityKind() {
        // We need to match on the TData type
        // Forward declarations needed:
        // - Line2D, Mask2D, Point2D<float>

        if constexpr (std::is_same_v<TData, Line2D>) {
            return EntityKind::LineEntity;
        } else if constexpr (std::is_same_v<TData, Mask2D>) {
            return EntityKind::MaskEntity;
        } else if constexpr (std::is_same_v<TData, Point2D<float>>) {
            return EntityKind::PointEntity;
        } else {
            // Fallback for unknown types - this will cause a compile error
            // if an unsupported type is used
            static_assert(std::is_same_v<TData, Line2D> ||
                                  std::is_same_v<TData, Mask2D> ||
                                  std::is_same_v<TData, Point2D<float>>,
                          "TData must be Line2D, Mask2D, or Point2D<float>");
            return EntityKind::LineEntity;// Never reached, but needed for compilation
        }
    }

    /**
     * @brief Materialize View/Lazy storage to owning storage in-place
     *
     * Mutation operations require owning storage. If the current backend is a
     * view or lazy storage, replaces @c _storage with a materialized copy.
     */
    void _ensureOwningStorage() {
        if (isStorageContiguous()) {
            return;
        }
        auto const materialized = materialize();
        _identity.unbindPreservingVersion();
        _invalidateStorageCache();
        _storage = std::move(materialized->_storage);
        _updateStorageCache();
    }

    /**
     * @brief Append multiple entries preserving EntityIds with a single cache update
     *
     * Used by moveByEntityIds to avoid per-entry cache invalidation on the target.
     *
     * @param entries Entries to append in storage order
     * @param notify If true, observers are notified after all entries are appended
     */
    void _appendPreservedEntries(
            std::vector<std::tuple<TimeFrameIndex, TData, EntityId>> const & entries,
            NotifyObservers notify) {
        if (entries.empty()) {
            return;
        }
        _invalidateStorageCache();
        _storage.reserve(_storage.size() + entries.size());
        for (auto const & [time, data, eid]: entries) {
            _storage.append(time, data, eid);
        }
        _identity.bumpVersion();
        _updateStorageCache();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    void _appendPreservedEntries(
            std::vector<std::tuple<TimeFrameIndex, TData, EntityId>> && entries,
            NotifyObservers notify) {
        if (entries.empty()) {
            return;
        }
        _invalidateStorageCache();
        _storage.reserve(_storage.size() + entries.size());
        for (auto & [time, data, eid]: entries) {
            _storage.append(time, std::move(data), eid);
        }
        _identity.bumpVersion();
        _updateStorageCache();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }
    }

    /**
     * @brief Clear all data at a specific time (internal helper)
     * 
     * This is the implementation method that directly clears data at a given time
     * without any timeframe conversion. It's used by the public clearAtTime method
     * and can be used by derived classes.
     * 
     * @param time The time to clear data at
     * @param notify Whether to notify observers after the operation
     * @return true if data was found and cleared, false otherwise
     */
    bool _clearAtTime(TimeFrameIndex time, NotifyObservers notify) {
        return static_cast<bool>(_clearAtTimeImpl(time, notify, /*build_receipt=*/false));
    }

    template<typename DerivedTarget>
    Neuralyzer::Entity::Lineage::CopyReceipt _copyByEntityIdsImpl(
            DerivedTarget & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            TimeFrame const * src_time_frame,
            TimeFrame const * dst_time_frame,
            bool build_receipt,
            std::unordered_set<EntityId> * out_minted_dst_ids) const {
        if (out_minted_dst_ids != nullptr) {
            out_minted_dst_ids->clear();
        }
        RaggedTimeSeries<TData> & target_base = target;
        auto const * dst_owning_const = target_base._storage.tryGetOwning();
        if (!dst_owning_const || target_base.isLazy()) {
            throw std::runtime_error("Cannot copy entries into view or lazy storage");
        }
        std::size_t const n_src = _storage.size();
        std::size_t const n_dst_before = dst_owning_const->size();
        if (entity_ids.empty() || n_src == 0U) {
            return {};
        }

        bool const convert_clock =
                (src_time_frame != nullptr && dst_time_frame != nullptr &&
                 src_time_frame != dst_time_frame);

        struct RaggedCopyEntry {
            std::size_t src_idx;
            TimeFrameIndex dst_time;
            bool is_new_time;
            std::size_t dst_cut;
            TData data;
        };
        std::vector<RaggedCopyEntry> staged;
        for (std::size_t i = 0U; i < n_src; ++i) {
            EntityId const eid = _storage.getEntityId(i);
            if (entity_ids.contains(eid)) {
                TimeFrameIndex const raw_t = _storage.getTime(i);
                TimeFrameIndex const dst_t =
                        convert_clock
                                ? convert_time_index(raw_t, src_time_frame, dst_time_frame)
                                : raw_t;
                auto const [blk_start, blk_end] = dst_owning_const->getTimeRange(dst_t);
                bool const is_new_time = (blk_start >= blk_end);
                staged.push_back(RaggedCopyEntry{
                        .src_idx = i,
                        .dst_time = dst_t,
                        .is_new_time = is_new_time,
                        .dst_cut = is_new_time ? n_dst_before : blk_end,
                        .data = _storage.getData(i)});
            }
        }
        if (staged.empty()) {
            return {};
        }

        std::size_t const copied_count = staged.size();
        std::ranges::stable_sort(staged, [](RaggedCopyEntry const & a, RaggedCopyEntry const & b) {
            if (a.is_new_time != b.is_new_time) {
                return !a.is_new_time;
            }
            if (a.dst_cut != b.dst_cut) {
                return a.dst_cut < b.dst_cut;
            }
            return a.dst_time < b.dst_time;
        });

        std::vector<EntityId> minted_ids(copied_count, EntityId{0});
        if (LockedEntityRegistry const dst_reg = acquireContainerRegistry(target_base._identity)) {
            dst_reg->mintElementIds(
                    target_base._identity.container_id, target_base.getEntityKind(), minted_ids);
        }
        if (out_minted_dst_ids != nullptr) {
            for (EntityId const eid: minted_ids) {
                if (eid.isValid()) {
                    out_minted_dst_ids->insert(eid);
                }
            }
        }

        target_base._invalidateStorageCache();
        target_base._storage.reserve(n_dst_before + copied_count);
        for (std::size_t m = 0U; m < copied_count; ++m) {
            target_base._storage.append(
                    staged[m].dst_time, std::move(staged[m].data), minted_ids[m]);
        }
        target_base._identity.bumpVersion();
        target_base._updateStorageCache();

        for (std::size_t m = 0U; m < copied_count; ++m) {
            assert(target_base._storage.getTime(staged[m].dst_cut + m) == staged[m].dst_time);
            assert(target_base._storage.getEntityId(staged[m].dst_cut + m) == minted_ids[m]);
        }

        if (notify == NotifyObservers::Yes) {
            target.notifyObservers();
        }

        if (!build_receipt) {
            return Neuralyzer::Entity::Lineage::CopyReceipt{.copied_count = copied_count};
        }

        std::vector<std::size_t> dst_cuts;
        std::vector<std::size_t> src_idx_by_cut;
        dst_cuts.reserve(copied_count);
        src_idx_by_cut.reserve(copied_count);
        for (RaggedCopyEntry const & entry: staged) {
            dst_cuts.push_back(entry.dst_cut);
            src_idx_by_cut.push_back(entry.src_idx);
        }
        return Neuralyzer::Entity::Lineage::CopyReceipt::fromSortedInsertCuts(
                n_dst_before, dst_cuts, src_idx_by_cut);
    }

    template<typename DerivedTarget>
    Neuralyzer::Entity::Lineage::TransferReceipt _moveByEntityIdsImpl(
            DerivedTarget & target,
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            bool build_receipt,
            std::unordered_set<EntityId> * out_moved_ids) {
        return _executePartitionTransfer(
                target,
                entity_ids.empty(),
                [&entity_ids](OwningRaggedStorage<TData> const & src_owning, std::size_t idx)
                        -> std::optional<TimeFrameIndex> {
                    if (entity_ids.contains(src_owning.getEntityId(idx))) {
                        return src_owning.getTime(idx);
                    }
                    return std::nullopt;
                },
                notify,
                build_receipt,
                out_moved_ids);
    }

    template<typename DerivedTarget>
    Neuralyzer::Entity::Lineage::TransferReceipt _moveByEntityIdsAtTimesImpl(
            DerivedTarget & target,
            std::unordered_map<EntityId, TimeFrameIndex> const & target_times_by_id,
            NotifyObservers notify,
            bool build_receipt,
            std::unordered_set<EntityId> * out_moved_ids) {
        return _executePartitionTransfer(
                target,
                target_times_by_id.empty(),
                [&target_times_by_id](OwningRaggedStorage<TData> const & src_owning, std::size_t idx)
                        -> std::optional<TimeFrameIndex> {
                    auto const it = target_times_by_id.find(src_owning.getEntityId(idx));
                    if (it != target_times_by_id.end()) {
                        return it->second;
                    }
                    return std::nullopt;
                },
                notify,
                build_receipt,
                out_moved_ids);
    }

    template<typename DerivedTarget, typename MatchFn>
    Neuralyzer::Entity::Lineage::TransferReceipt _executePartitionTransfer(
            DerivedTarget & target,
            bool request_empty,
            MatchFn && match_dst_time,
            NotifyObservers notify,
            bool build_receipt,
            std::unordered_set<EntityId> * out_moved_ids) {
        if (out_moved_ids != nullptr) {
            out_moved_ids->clear();
        }
        RaggedTimeSeries<TData> & target_base = target;
        auto const * src_owning_const = _storage.tryGetOwning();
        auto const * dst_owning_const = target_base._storage.tryGetOwning();
        if (!src_owning_const || !dst_owning_const) {
            throw std::runtime_error("Cannot move entries to or from view or lazy storage");
        }
        std::size_t const n_src_before = src_owning_const->size();
        std::size_t const n_dst_before = dst_owning_const->size();
        if (request_empty || &target_base == this || n_src_before == 0U) {
            return {};
        }

        // Read-only match scan so 0-match calls perform zero CoW detaches and zero heap allocations
        std::vector<std::pair<std::size_t, TimeFrameIndex>> matched_src;
        for (std::size_t i = 0U; i < n_src_before; ++i) {
            if (auto const dst_t = match_dst_time(*src_owning_const, i)) {
                matched_src.emplace_back(i, *dst_t);
            }
        }
        if (matched_src.empty()) {
            return {};
        }

        struct RaggedMoveEntry {
            std::size_t src_idx;
            TimeFrameIndex dst_time;
            bool is_new_time;
            std::size_t dst_cut;
            TData data;
            EntityId eid;
        };

        std::size_t const moved_count = matched_src.size();
        _invalidateStorageCache();
        auto * src_owning = _storage.template tryGet<OwningRaggedStorage<TData>>();
        assert(src_owning != nullptr);

        std::vector<RaggedMoveEntry> to_move;
        to_move.reserve(moved_count);
        std::vector<std::size_t> erased_src_indices;
        erased_src_indices.reserve(moved_count);
        std::vector<EntityId> moved_ids;
        moved_ids.reserve(moved_count);

        for (auto const & [src_idx, dst_t]: matched_src) {
            erased_src_indices.push_back(src_idx);
            EntityId const eid = src_owning->getEntityId(src_idx);
            if (eid.isValid()) {
                moved_ids.push_back(eid);
                if (out_moved_ids != nullptr) {
                    out_moved_ids->insert(eid);
                }
            }
            auto const [blk_start, blk_end] = dst_owning_const->getTimeRange(dst_t);
            bool const is_new_time = (blk_start >= blk_end);
            std::size_t const dst_cut = is_new_time ? n_dst_before : blk_end;
            to_move.push_back(RaggedMoveEntry{
                    .src_idx = src_idx,
                    .dst_time = dst_t,
                    .is_new_time = is_new_time,
                    .dst_cut = dst_cut,
                    .data = std::move(src_owning->getMutableData(src_idx)),
                    .eid = eid});
        }

        src_owning->removeBySortedIndices(erased_src_indices);
        _identity.bumpVersion();
        _updateStorageCache();

        std::ranges::stable_sort(to_move, [](RaggedMoveEntry const & a, RaggedMoveEntry const & b) {
            if (a.is_new_time != b.is_new_time) {
                return !a.is_new_time;
            }
            if (a.dst_cut != b.dst_cut) {
                return a.dst_cut < b.dst_cut;
            }
            return a.dst_time < b.dst_time;
        });

        target_base._invalidateStorageCache();
        target_base._storage.reserve(n_dst_before + moved_count);
        for (RaggedMoveEntry & entry: to_move) {
            target_base._storage.append(entry.dst_time, std::move(entry.data), entry.eid);
        }
        target_base._identity.bumpVersion();
        target_base._updateStorageCache();

        for (std::size_t m = 0U; m < moved_count; ++m) {
            assert(target_base._storage.getTime(to_move[m].dst_cut + m) == to_move[m].dst_time);
            assert(target_base._storage.getEntityId(to_move[m].dst_cut + m) == to_move[m].eid);
        }

        if (!moved_ids.empty()) {
            LockedEntityRegistry const src_reg = acquireContainerRegistry(_identity);
            LockedEntityRegistry const dst_reg = acquireContainerRegistry(target_base._identity);
            if (dst_reg && target_base.containerId().isValid()) {
                if (src_reg && src_reg.get() != dst_reg.get()) {
                    src_reg->rebindOwners(moved_ids, EntityId{0});
                }
                dst_reg->rebindOwners(moved_ids, target_base.containerId());
            } else if (src_reg) {
                src_reg->rebindOwners(moved_ids, EntityId{0});
            }
        }

        if (notify == NotifyObservers::Yes) {
            target.notifyObservers();
            notifyObservers();
        }

        if (!build_receipt) {
            return Neuralyzer::Entity::Lineage::TransferReceipt{.moved_count = moved_count};
        }

        std::vector<std::size_t> dst_cuts;
        std::vector<std::size_t> src_idx_by_cut;
        dst_cuts.reserve(moved_count);
        src_idx_by_cut.reserve(moved_count);
        for (RaggedMoveEntry const & entry: to_move) {
            dst_cuts.push_back(entry.dst_cut);
            src_idx_by_cut.push_back(entry.src_idx);
        }
        return Neuralyzer::Entity::Lineage::TransferReceipt::fromSortedInsertCuts(
                n_src_before, erased_src_indices, n_dst_before, dst_cuts, src_idx_by_cut);
    }

    Neuralyzer::Entity::Lineage::RemovalReceipt _clearByEntityIdsImpl(
            std::unordered_set<EntityId> const & entity_ids,
            NotifyObservers notify,
            bool build_receipt) {
        auto const * owning_const = _storage.tryGetOwning();
        if (!owning_const) {
            throw std::runtime_error("Cannot clear entries from view or lazy storage");
        }
        std::size_t const n_before = owning_const->size();
        if (entity_ids.empty() || n_before == 0U) {
            return {};
        }

        std::span<EntityId const> const id_span = owning_const->entityIdsSpan();
        std::vector<std::size_t> erased_indices;
        std::vector<EntityId> removed_ids;
        for (std::size_t i = 0U; i < n_before; ++i) {
            EntityId const eid = id_span[i];
            if (entity_ids.contains(eid)) {
                erased_indices.push_back(i);
                if (eid.isValid()) {
                    removed_ids.push_back(eid);
                }
            }
        }
        if (erased_indices.empty()) {
            return {};
        }

        _invalidateStorageCache();
        auto * owning = _storage.template tryGet<OwningRaggedStorage<TData>>();
        assert(owning != nullptr);
        std::size_t const removed = owning->removeBySortedIndices(erased_indices);
        _updateStorageCache();

        if (removed == 0U) {
            return {};
        }
        _identity.bumpVersion();
        if (LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
            reg && !removed_ids.empty()) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
        }
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }

        Neuralyzer::Entity::Lineage::RemovalReceipt receipt;
        receipt.removed_count = removed;
        if (build_receipt) {
            receipt.survivors =
                    Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromErasedIndices(
                            n_before, erased_indices);
        }
        return receipt;
    }

    Neuralyzer::Entity::Lineage::RemovalReceipt _clearAtTimeImpl(
            TimeFrameIndex time,
            NotifyObservers notify,
            bool build_receipt) {
        auto const * owning_const = _storage.tryGetOwning();
        if (!owning_const) {
            throw std::runtime_error("Cannot clear entries from view or lazy storage");
        }
        std::size_t const n_before = owning_const->size();
        auto const [start, end] = owning_const->getTimeRange(time);
        if (start >= end) {
            return {};
        }

        LockedEntityRegistry const reg = acquireContainerRegistry(_identity);
        std::vector<EntityId> removed_ids;
        if (reg) {
            std::span<EntityId const> const slice =
                    owning_const->entityIdsSpan().subspan(start, end - start);
            removed_ids.reserve(slice.size());
            for (EntityId const eid: slice) {
                if (eid.isValid()) {
                    removed_ids.push_back(eid);
                }
            }
        }

        _invalidateStorageCache();
        std::size_t const removed = _storage.removeAtTime(time);
        _updateStorageCache();
        if (removed == 0U) {
            return {};
        }
        if (reg && !removed_ids.empty()) {
            reg->markDeletedBatch(removed_ids, NotifyObservers::No);
        }
        _identity.bumpVersion();
        if (notify == NotifyObservers::Yes) {
            notifyObservers();
        }

        Neuralyzer::Entity::Lineage::RemovalReceipt receipt;
        receipt.removed_count = removed;
        if (build_receipt) {
            receipt.survivors =
                    Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1::fromErasedContiguousRange(
                            n_before, start, removed);
        }
        return receipt;
    }

    // ========== Protected Member Variables ==========

    /// Storage for time series data using type-erased wrapper
    /// Default-constructs with OwningRaggedStorage backend
    RaggedStorageWrapper<TData> _storage;

    /// Cached pointers for fast-path iteration when storage is contiguous
    /// This cache is invalidated and refreshed eagerly on every mutation
    RaggedStorageCache<TData> _cached_storage;

    /// Image size metadata
    ImageSize _image_size;

    /// Associated time frame for temporal indexing
    std::shared_ptr<TimeFrame> _time_frame{nullptr};

    /// Intrinsic container identity & 1-based mutation revision counter
    ContainerIdentity _identity{};

    /**
     * @brief Update the cached storage pointers
     * 
     * Called after any modification to the storage to update the cache.
     * If storage is contiguous (owning or contiguous view), the cache will be valid.
     * If storage is non-contiguous (sparse view or lazy), the cache will be invalid.
     */
    void _updateStorageCache() {
        _cached_storage = _storage.tryGetCache();
    }

    /**
     * @brief Invalidate the storage cache
     * 
     * Called before modifications to ensure cache is refreshed after.
     */
    void _invalidateStorageCache() {
        _cached_storage = RaggedStorageCache<TData>{};
    }

    void _assertCacheCoherent() const {
#ifndef NDEBUG
        auto const fresh = _storage.tryGetCache();
        assert(_cached_storage.is_contiguous == fresh.is_contiguous &&
               "RaggedTimeSeries: _cached_storage.is_contiguous out of sync with _storage");
        assert(_cached_storage.cache_size == fresh.cache_size &&
               "RaggedTimeSeries: _cached_storage.cache_size out of sync with _storage");
        assert(_cached_storage.times_ptr == fresh.times_ptr &&
               "RaggedTimeSeries: _cached_storage.times_ptr out of sync with _storage");
        assert(_cached_storage.data_ptr == fresh.data_ptr &&
               "RaggedTimeSeries: _cached_storage.data_ptr out of sync with _storage");
        assert(_cached_storage.entity_ids_ptr == fresh.entity_ids_ptr &&
               "RaggedTimeSeries: _cached_storage.entity_ids_ptr out of sync with _storage");
#endif
    }
};

// RaggedTimeSeriesView wraps a RaggedTimeSeries and provides a proper range interface
// It caches the elements view to ensure begin()/end() return compatible iterators
template<typename TData>
class RaggedTimeSeriesView : public std::ranges::view_interface<RaggedTimeSeriesView<TData>> {
public:
    // The underlying elements view type from RaggedTimeSeries::elements()
    using ElementsView = decltype(std::declval<RaggedTimeSeries<TData> const &>().elements());

private:
    // We store the view by value to ensure iterator compatibility
    // mutable because begin()/end() are const but we need to lazily initialize
    mutable std::optional<ElementsView> _cached_view;
    RaggedTimeSeries<TData> const * _ts = nullptr;

    void ensureView() const {
        if (!_cached_view.has_value() && _ts != nullptr) {
            _cached_view.emplace(_ts->elements());
        }
    }

public:
    RaggedTimeSeriesView() = default;
    explicit RaggedTimeSeriesView(RaggedTimeSeries<TData> const & ts)
        : _ts(&ts) {}

    auto begin() const {
        ensureView();
        if (_cached_view.has_value()) {
            return _cached_view->begin();
        }
        return std::ranges::iterator_t<ElementsView>{};
    }

    auto end() const {
        ensureView();
        if (_cached_view.has_value()) {
            return _cached_view->end();
        }
        return std::ranges::sentinel_t<ElementsView>{};
    }

    // Convenience method for explicit flattening
    [[nodiscard]] auto flatten() const { return _ts->elements(); }
    [[nodiscard]] auto elements() const { return _ts->elements(); }

    // Size information
    [[nodiscard]] std::size_t size() const { return _ts ? _ts->getTotalEntryCount() : 0; }
    [[nodiscard]] bool empty() const { return size() == 0; }
};

template<typename TData>
auto RaggedTimeSeries<TData>::view() const {
    return RaggedTimeSeriesView<TData>(*this);
}

extern template class RaggedTimeSeries<Point2D<float>>;
extern template class RaggedTimeSeries<Line2D>;
extern template class RaggedTimeSeries<Mask2D>;

extern template class RaggedTimeSeriesView<Point2D<float>>;
extern template class RaggedTimeSeriesView<Line2D>;
extern template class RaggedTimeSeriesView<Mask2D>;

#endif// RAGGED_TIME_SERIES_HPP

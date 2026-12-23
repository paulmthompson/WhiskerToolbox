/**
 * @file RaggedAnalogTimeSeries.hpp
 * @brief Ragged floating-point time series allowing multiple values per timestamp without per-element EntityIds.
 *
 * Specializes `RaggedTimeSeries<float, false>` so variable-length per-timestamp `float` payloads
 * share the unified contiguous Structure-of-Arrays (SoA) storage, Copy-on-Write views, and lazy
 * storage backends without allocating an `EntityId` column or minting per-element slots in
 * `EntityRegistry`. Container-level identity and revision tracking remain active via
 * `ContainerIdentity`.
 *
 * @note Owns non-spatial ragged `float` conveniences and explicit template instantiations for
 *       `RaggedTimeSeries<float, false>`; does not own spatial canvas metadata or per-element
 *       entity lifecycle.
 */

#ifndef RAGGED_ANALOG_TIME_SERIES_HPP
#define RAGGED_ANALOG_TIME_SERIES_HPP

#include "RaggedTimeSeries/RaggedTimeSeries.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <concepts>
#include <cstddef>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

template<>
struct RaggedElementTraits<float> {
    static constexpr DM_DataType dm_data_type = DM_DataType::RaggedAnalog;
    static constexpr bool has_entity_kind = false;
    static constexpr EntityKind entity_kind = EntityKind::ContainerEntity;
};

extern template class OwningRaggedStorage<float, false>;
extern template class ViewRaggedStorage<float, false>;
extern template class RaggedStorageWrapper<float, false>;
extern template class RaggedTimeSeries<float, false>;
extern template class RaggedTimeSeriesView<float, false>;

/**
 * @brief Ragged analog time series storing variable-length `float` collections per timestamp.
 *
 * Inherits contiguous SoA storage, zero-copy Copy-on-Write slicing (`createView`, `createFullView`,
 * `withTimeFrame`), lazy view storage (`createFromView`, `materialize`), and flat element iteration
 * (`elements`, `elementsView`, `view`) from `RaggedTimeSeries<float, false>`, while exposing
 * `float`-specific convenience constructors and slice helpers.
 */
class RaggedAnalogTimeSeries : public RaggedTimeSeries<float, false> {
public:
    // ========== Type Traits ==========
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<RaggedAnalogTimeSeries, float> {
        static constexpr std::string_view type_name{"RaggedAnalogTimeSeries"};
        static constexpr DM_DataType dm_data_type = DM_DataType::RaggedAnalog;
        static constexpr bool is_ragged = true;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = false;
        static constexpr bool is_spatial = false;
    };

    /// Alias preserving concept-compliant flattened element type (`time()`, `value()`, `data()`).
    using FlatElement = RaggedElement;

    // ========== Constructors ==========
    RaggedAnalogTimeSeries() = default;
    ~RaggedAnalogTimeSeries() override = default;

    /**
     * @brief Construct from a range of `(TimeFrameIndex, payload)` pairs.
     *
     * Accepts any input range whose elements expose `.first` convertible to `TimeFrameIndex`
     * and `.second` convertible to `float`, `std::span<float const>`, or a range of `float`s.
     */
    template<std::ranges::input_range R>
        requires requires(std::ranges::range_value_t<R> pair) {
            { pair.first } -> std::convertible_to<TimeFrameIndex>;
            { pair.second };
        }
    explicit RaggedAnalogTimeSeries(R && time_value_pairs)
        : RaggedTimeSeries<float, false>() {
        if constexpr (std::ranges::sized_range<R> &&
                      std::convertible_to<
                              decltype(std::declval<std::ranges::range_reference_t<R>>().second),
                              float>) {
            _storage.reserve(std::ranges::size(time_value_pairs));
        }

        _invalidateStorageCache();
        for (auto && [time, values]: time_value_pairs) {
            if constexpr (std::convertible_to<decltype(values), float>) {
                _storage.append(time, static_cast<float>(values));
            } else if constexpr (std::constructible_from<std::span<float const>, decltype(values)>) {
                _storage.appendBatch(time, std::span<float const>{values});
            } else if constexpr (std::ranges::range<decltype(values)>) {
                std::vector<float> const vec(std::ranges::begin(values), std::ranges::end(values));
                _storage.appendBatch(time, std::span<float const>{vec});
            }
        }
        _updateStorageCache();
    }

    RaggedAnalogTimeSeries(RaggedAnalogTimeSeries const &) = delete;
    RaggedAnalogTimeSeries & operator=(RaggedAnalogTimeSeries const &) = delete;

    RaggedAnalogTimeSeries(RaggedAnalogTimeSeries &&) = default;
    RaggedAnalogTimeSeries & operator=(RaggedAnalogTimeSeries &&) noexcept = default;

    // ========== Lazy Transform Factory & Materialization ==========

    /**
     * @brief Create a lazy `RaggedAnalogTimeSeries` backed by a random-access range view.
     */
    template<std::ranges::random_access_range ViewType>
    [[nodiscard]] static std::shared_ptr<RaggedAnalogTimeSeries> createFromView(
            ViewType view,
            std::shared_ptr<TimeFrame> time_frame) {
        return RaggedTimeSeries<float, false>::template createFromView<RaggedAnalogTimeSeries>(
                std::move(view), std::move(time_frame));
    }

    /**
     * @brief Materialize any storage backend (lazy, view, or owning) into owning storage.
     */
    [[nodiscard]] std::shared_ptr<RaggedAnalogTimeSeries> materialize() const {
        return _materializeAs<RaggedAnalogTimeSeries>();
    }

    // ========== Float-Specific Data Access & Compatibility Wrappers ==========

    /**
     * @brief Get the contiguous span of `float` values at @p time.
     *
     * Equivalent to `getSpanAtTime(time)`. Returns an empty span when @p time is absent
     * or when the underlying backend cannot expose a contiguous slice (lazy or sparse view).
     *
     * @perf_role RaggedAnalogTimeSeries::steady_query
     * @perf_time NlgN
     * @perf_alloc zero
     */
    [[nodiscard]] std::span<float const> getDataAtTime(TimeFrameIndex time) const {
        return getSpanAtTime(time);
    }

    /**
     * @brief Get the contiguous span of `float` values at @p time_index_and_frame.
     */
    [[nodiscard]] std::span<float const> getDataAtTime(
            TimeIndexAndFrame const & time_index_and_frame) const {
        return getSpanAtTime(time_index_and_frame);
    }

    /**
     * @brief Materialize the values at @p time into a `std::vector<float>` (works with lazy storage).
     */
    [[nodiscard]] std::vector<float> getValuesAtTimeVec(TimeFrameIndex time) const;

    /**
     * @brief Collect all distinct `TimeFrameIndex` values that have data into a vector.
     */
    [[nodiscard]] std::vector<TimeFrameIndex> getTimeIndices() const;

    /**
     * @brief Get the number of distinct time points with data.
     */
    [[nodiscard]] std::size_t getNumTimePoints() const {
        return getTimeCount();
    }

    /**
     * @brief Get the total number of `float` values across all times.
     */
    [[nodiscard]] std::size_t getTotalValueCount() const {
        return getTotalEntryCount();
    }

    /**
     * @brief Append a batch of `float` values at @p time by copying.
     *
     * @perf_role RaggedAnalogTimeSeries::monotonic_append
     * @perf_time NlgN
     * @perf_alloc linear_bytes linear_allocs max_same_time_allocs=100
     */
    void appendAtTime(TimeFrameIndex time, std::vector<float> const & data, NotifyObservers notify) {
        addAtTime(time, data, notify);
    }

    /**
     * @brief Append a batch of `float` values at @p time by moving.
     */
    void appendAtTime(TimeFrameIndex time, std::vector<float> && data, NotifyObservers notify) {
        addAtTime(time, std::move(data), notify);
    }

    /**
     * @brief Lazy range view yielding `(TimeFrameIndex, std::span<float const>)` per timestamp.
     *
     * For lazy storage backends, spans are empty; use `getValuesAtTimeVec()` when lazy support
     * is required.
     */
    [[nodiscard]] auto time_slices() const {
        return _storage.timeRanges() | std::views::transform([this](auto const & entry) {
                   return std::make_pair(entry.first, _storage.getSpanAtTime(entry.first));
               });
    }
};

using RaggedAnalogTimeSeriesView = RaggedTimeSeriesView<float, false>;

#endif// RAGGED_ANALOG_TIME_SERIES_HPP

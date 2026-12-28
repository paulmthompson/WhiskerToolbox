/**
 * @file StochasticDataBuilders.hpp
 * @brief DataManager-free stochastic payload synthesizers, mutators, and container factories
 *
 * Designed to complement the deterministic builders in `tests/DataManager/fixtures/builders/`
 * for property-based and randomized state-machine fuzzing without taking any dependency on
 * `DataManager` or `ShadowOracle`.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_DATA_BUILDERS_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_DATA_BUILDERS_HPP

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "stochastic/FuzzRng.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Synthesize a deterministic, non-trivial geometry payload (`Point2D<float>`, `Line2D`, or `Mask2D`)
 *        parameterized by a monotonic @p serial number.
 */
template<typename TData>
[[nodiscard]] TData synthesizeRaggedPayload(std::uint64_t serial) {
    if constexpr (std::is_same_v<TData, Point2D<float>>) {
        return Point2D<float>{
                static_cast<float>((serial % 7ULL) + 1ULL),
                static_cast<float>(((serial * 3ULL) % 7ULL) + 1ULL)};
    } else if constexpr (std::is_same_v<TData, Line2D>) {
        auto const x0 = static_cast<float>((serial % 6ULL) + 1ULL);
        auto const y0 = static_cast<float>(((serial * 2ULL) % 6ULL) + 1ULL);
        return Line2D{std::vector<float>{x0, x0 + 1.0f}, std::vector<float>{y0, y0 + 0.5f}};
    } else if constexpr (std::is_same_v<TData, Mask2D>) {
        auto const px = static_cast<std::uint32_t>((serial % 6ULL) + 1ULL);
        auto const py = static_cast<std::uint32_t>(((serial * 3ULL) % 6ULL) + 1ULL);
        return Mask2D{std::vector<std::uint32_t>{px, px + 1U}, std::vector<std::uint32_t>{py, py}};
    } else if constexpr (std::is_same_v<TData, float>) {
        return static_cast<float>(serial % 11ULL) * 0.5f - 2.0f;
    } else {
        static_assert(!sizeof(TData), "Unsupported TData in synthesizeRaggedPayload");
    }
}

/**
 * @brief Deterministically mutate an existing geometry payload in place without changing identity.
 */
template<typename TData>
void mutateRaggedPayloadInPlace(TData & payload, std::uint64_t serial) {
    if constexpr (std::is_same_v<TData, Point2D<float>>) {
        payload.x += 0.25f;
        payload.y = static_cast<float>(serial % 7ULL) + 0.5f;
    } else if constexpr (std::is_same_v<TData, Line2D>) {
        payload = synthesizeRaggedPayload<Line2D>(serial);
        payload.push_back(Point2D<float>{1.0f, 2.0f});
    } else if constexpr (std::is_same_v<TData, Mask2D>) {
        auto const px = static_cast<std::uint32_t>((serial % 6ULL) + 1ULL);
        auto const py = static_cast<std::uint32_t>(((serial + 2ULL) % 6ULL) + 1ULL);
        payload = Mask2D{std::vector<std::uint32_t>{px}, std::vector<std::uint32_t>{py}};
    } else {
        static_assert(!sizeof(TData), "Unsupported TData in mutateRaggedPayloadInPlace");
    }
}

/**
 * @brief Build a deterministic `float` vector of length @p count tagged by @p serial (for `TensorData` rows/buffers).
 */
[[nodiscard]] inline std::vector<float> makeSerialFloatVector(
        std::size_t count,// NOLINT(bugprone-easily-swappable-parameters)
        std::uint64_t serial) {
    std::vector<float> out(count, 0.0f);
    for (std::size_t c = 0; c < count; ++c) {
        out[c] = static_cast<float>((serial + c) % 19ULL) * 0.5f;
    }
    return out;
}

/**
 * @brief Build an unregistered `RaggedTimeSeries`-derived container (`PointData`, `LineData`, `MaskData`)
 *        populated with `3..5` random elements.
 */
template<Neuralyzer::TypeTraits::RaggedContainer DerivedT>
[[nodiscard]] std::shared_ptr<DerivedT> makeRandomRaggedContainer(
        std::mt19937_64 & rng,
        std::uint64_t & next_serial,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) {
    using TData = Neuralyzer::TypeTraits::element_type_t<DerivedT>;
    auto builder = DerivedT::builder();
    std::size_t const init_n = 3U + randomIndex(rng, 3U);
    builder.reserve(init_n);
    for (std::size_t i = 0; i < init_n; ++i) {
        builder.append(
                randomFrame(rng, max_frame_inclusive),
                synthesizeRaggedPayload<TData>(next_serial++));
    }
    auto obj = std::move(builder).build();
    if constexpr (Neuralyzer::TypeTraits::SpatialContainer<DerivedT>) {
        obj->setImageSize(ImageSize{.width = 8, .height = 8});
    }
    return obj;
}

/**
 * @brief Build an unregistered `DigitalEventSeries` populated with `3..6` random timestamps.
 */
[[nodiscard]] inline std::shared_ptr<DigitalEventSeries> makeRandomDigitalEventSeries(
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) {
    std::vector<TimeFrameIndex> init_events;
    std::size_t const init_n = 3U + randomIndex(rng, 4U);
    init_events.reserve(init_n);
    for (std::size_t i = 0; i < init_n; ++i) {
        init_events.push_back(randomFrame(rng, max_frame_inclusive));
    }
    return std::make_shared<DigitalEventSeries>(std::move(init_events));
}

/**
 * @brief Build an unregistered `IntervalLayout::Disjoint` `DigitalIntervalSeries` with `2..4` random intervals.
 */
[[nodiscard]] inline std::shared_ptr<DigitalIntervalSeries> makeRandomDisjointIntervalSeries(
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) {
    std::vector<TimeFrameInterval> init_ivs;
    std::size_t const init_n = 2U + randomIndex(rng, 3U);
    init_ivs.reserve(init_n);
    for (std::size_t i = 0; i < init_n; ++i) {
        init_ivs.push_back(randomShortInterval(rng, max_frame_inclusive));
    }
    return std::make_shared<DigitalIntervalSeries>(std::move(init_ivs));
}

/**
 * @brief Build an unregistered `IntervalLayout::Overlapping` `DigitalIntervalSeries` with `2..4` random intervals.
 */
[[nodiscard]] inline std::shared_ptr<DigitalIntervalSeries> makeRandomOverlappingIntervalSeries(
        std::shared_ptr<TimeFrame> const & clock,
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) {
    std::vector<TimeFrameInterval> init_ivs;
    std::size_t const init_n = 2U + randomIndex(rng, 3U);
    init_ivs.reserve(init_n);
    for (std::size_t i = 0; i < init_n; ++i) {
        init_ivs.push_back(randomShortInterval(rng, max_frame_inclusive));
    }
    return DigitalIntervalSeries::createOverlapping(std::move(init_ivs), clock);
}

/**
 * @brief Build a compact dense `AnalogTimeSeries` (24 consecutive samples).
 */
[[nodiscard]] inline std::shared_ptr<AnalogTimeSeries> makeSampleDenseAnalogTimeSeries() {
    std::vector<float> dense_vals(24U, 0.0f);
    for (std::size_t i = 0; i < dense_vals.size(); ++i) {
        dense_vals[i] = static_cast<float>(i) * 0.25f;
    }
    return std::make_shared<AnalogTimeSeries>(std::move(dense_vals), std::size_t{24U});
}

/**
 * @brief Build a compact sparse `AnalogTimeSeries` (6 irregular sample timestamps).
 */
[[nodiscard]] inline std::shared_ptr<AnalogTimeSeries> makeSampleSparseAnalogTimeSeries() {
    std::vector<float> sparse_vals = {1.0f, 2.5f, -1.25f, 4.0f, 8.5f, 0.5f};
    std::vector<TimeFrameIndex> sparse_times = {
            TimeFrameIndex{1}, TimeFrameIndex{4}, TimeFrameIndex{9},
            TimeFrameIndex{15}, TimeFrameIndex{22}, TimeFrameIndex{29}};
    return std::make_shared<AnalogTimeSeries>(std::move(sparse_vals), std::move(sparse_times));
}

/**
 * @brief Build a 3x2 ordinal-row `TensorData`.
 */
[[nodiscard]] inline std::shared_ptr<TensorData> makeSampleOrdinalTensor() {
    return std::make_shared<TensorData>(TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3U, 2U, {"c0", "c1"}));
}

/**
 * @brief Build a 2x2 interval-row `TensorData` bound to @p clock.
 */
[[nodiscard]] inline std::shared_ptr<TensorData> makeSampleIntervalTensor(
        std::shared_ptr<TimeFrame> const & clock) {
    std::vector<TimeFrameInterval> const row_ivs = {
            TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{4}},
            TimeFrameInterval{TimeFrameIndex{8}, TimeFrameIndex{12}}};
    return std::make_shared<TensorData>(TensorData::createFromIntervals(
            {0.5f, 1.5f, 2.5f, 3.5f}, 2U, 2U, row_ivs, clock, {"f0", "f1"}));
}

/**
 * @brief Build a 3x2 `TimeFrameIndex`-row `TensorData` bound to @p clock.
 */
[[nodiscard]] inline std::shared_ptr<TensorData> makeSampleTimeIndexedTensor(
        std::shared_ptr<TimeFrame> const & clock) {
    auto time_idx_storage = TimeIndexStorageFactory::createFromTimeIndices(
            {TimeFrameIndex{2}, TimeFrameIndex{10}, TimeFrameIndex{20}});
    return std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            {1.0f, 10.0f, 2.0f, 20.0f, 3.0f, 30.0f},
            3U,
            2U,
            std::move(time_idx_storage),
            clock,
            {"ch0", "ch1"}));
}

/**
 * @brief Build a 4x2 runtime `LazyColumnTensorStorage`-backed `TensorData`.
 */
[[nodiscard]] inline std::shared_ptr<TensorData> makeSampleLazyColumnTensor() {
    std::vector<ColumnSource> lazy_cols;
    lazy_cols.push_back(ColumnSource{
            .name = "lazy_0",
            .provider = []() { return std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}; },
            .cache = std::nullopt});
    lazy_cols.push_back(ColumnSource{
            .name = "lazy_1",
            .provider = []() { return std::vector<float>{5.0f, 6.0f, 7.0f, 8.0f}; },
            .cache = std::nullopt});
    return std::make_shared<TensorData>(TensorData::createFromLazyColumns(
            4U, std::move(lazy_cols), RowDescriptor::ordinal(4U)));
}

/**
 * @brief Build a 3x2 `RowType::EntityId` foreign-key `TensorData`.
 */
[[nodiscard]] inline std::shared_ptr<TensorData> makeSampleEntityIdTensor(
        std::vector<EntityId> entity_ids = {EntityId{1}, EntityId{2}, EntityId{3}},
        std::shared_ptr<TimeFrame> const & clock = nullptr) {
    std::size_t const n_rows = entity_ids.size();
    std::vector<float> flat(n_rows * 2U, 0.0f);
    for (std::size_t r = 0; r < n_rows; ++r) {
        flat[r * 2U + 0U] = static_cast<float>(r) * 1.5f + 0.25f;
        flat[r * 2U + 1U] = static_cast<float>(r) * 2.5f + 0.75f;
    }
    return std::make_shared<TensorData>(TensorData::createFromEntityIds(
            flat, n_rows, 2U, std::move(entity_ids), clock, {"fk0", "fk1"}));
}

// ============================================================================
// Framework-Agnostic Spec-Driven Container Synthesis (FuzzTest & PRNG Shared)
// ============================================================================

/// All 8 non-media `DM_DataType` container families supported by `buildFuzzContainer()`.
inline constexpr std::array<DM_DataType, 8> kSynthesizableContainerDataTypes = {
        DM_DataType::Analog,
        DM_DataType::RaggedAnalog,
        DM_DataType::DigitalEvent,
        DM_DataType::DigitalInterval,
        DM_DataType::Points,
        DM_DataType::Line,
        DM_DataType::Mask,
        DM_DataType::Tensor};

/**
 * @brief Single element or row payload specification inside a synthetic test container.
 */
struct FuzzSamplePayload {
    std::int64_t time_offset = 0;///< Storage `TimeFrameIndex` offset in `[0, 560]`
    float primary = 0.0f;        ///< Sample value, point `x`, interval width seed, or cell value
    float secondary = 0.0f;      ///< Point `y`, polyline step delta, or mask `y` seed
    std::uint8_t sub_count = 1;  ///< Vertices per polyline or pixels per mask (`[0, 16]`)
};

/**
 * @brief Framework-agnostic specification of a small synthetic `DataTypeVariant` container.
 *
 * Consumed directly by coverage-guided Google `FuzzTest` `StructOf` domains (preserving raw
 * IEEE-754 float mutations such as `NaN`, `+-Inf`, and large excursions) as well as seeded
 * `std::mt19937_64` callers via `makeRandomContainerSpec()`.
 */
struct FuzzContainerSpec {
    DM_DataType data_type = DM_DataType::Analog;
    std::uint8_t clock_mode = 0;           ///< Selects clock stride (`% 3`), layout (`& 1`), and tensor row/storage kind (`% 5`)
    std::uint8_t tensor_cols = 1;          ///< Column count `[1, 8]` for `DM_DataType::Tensor`
    std::vector<FuzzSamplePayload> samples;///< Bounded element/row payloads (`[0, 32]`)
};

/**
 * @brief Build a monotonic `TimeFrame` (700 frames) with unit (`% 3 == 0`), 10-tick (`% 3 == 1`),
 *        or deterministic variable (`% 3 == 2`) tick spacing.
 */
[[nodiscard]] std::shared_ptr<TimeFrame> makeFuzzTimeFrame(std::uint8_t clock_mode);

/**
 * @brief Convert one `FuzzSamplePayload` into a ragged element (`float`, `Point2D<float>`,
 *        `Line2D`, or `Mask2D`).
 */
template<typename TData>
[[nodiscard]] TData synthesizeRaggedPayloadFromSample(
        FuzzSamplePayload const & sample,
        std::int32_t canvas_extent = 32) {
    if constexpr (std::is_same_v<TData, float>) {
        return sample.primary;
    } else if constexpr (std::is_same_v<TData, Point2D<float>>) {
        return Point2D<float>{sample.primary, sample.secondary};
    } else if constexpr (std::is_same_v<TData, Line2D>) {
        std::size_t const v_count = std::min<std::size_t>(sample.sub_count, 16U);
        std::vector<float> xs;
        std::vector<float> ys;
        xs.reserve(v_count);
        ys.reserve(v_count);
        for (std::size_t v = 0U; v < v_count; ++v) {
            xs.push_back(sample.primary + static_cast<float>(v) * sample.secondary);
            ys.push_back(sample.secondary - static_cast<float>(v) * 0.5f);
        }
        return Line2D{xs, ys};
    } else if constexpr (std::is_same_v<TData, Mask2D>) {
        std::uint32_t const extent = static_cast<std::uint32_t>(std::max<std::int32_t>(canvas_extent, 1));
        std::size_t const p_count = std::min<std::size_t>(sample.sub_count, 16U);
        std::vector<std::uint32_t> xs;
        std::vector<std::uint32_t> ys;
        xs.reserve(p_count);
        ys.reserve(p_count);
        std::uint32_t const base_x =
                std::isfinite(sample.primary)
                        ? (static_cast<std::uint32_t>(std::abs(sample.primary)) % extent)
                        : 0U;
        std::uint32_t const base_y =
                std::isfinite(sample.secondary)
                        ? (static_cast<std::uint32_t>(std::abs(sample.secondary)) % extent)
                        : 0U;
        for (std::size_t p = 0U; p < p_count; ++p) {
            xs.push_back((base_x + static_cast<std::uint32_t>(p % 4U)) % extent);
            ys.push_back((base_y + static_cast<std::uint32_t>(p / 4U)) % extent);
        }
        return Mask2D{xs, ys};
    } else {
        static_assert(!sizeof(TData), "Unsupported TData in synthesizeRaggedPayloadFromSample");
    }
}

/**
 * @brief Build any `RaggedContainer` (`PointData`, `LineData`, `MaskData`, or
 *        `RaggedAnalogTimeSeries`) from a span of `FuzzSamplePayload` items.
 */
template<Neuralyzer::TypeTraits::RaggedContainer DerivedT>
[[nodiscard]] std::shared_ptr<DerivedT> buildRaggedContainerFromSamples(
        std::span<FuzzSamplePayload const> samples,
        std::shared_ptr<TimeFrame> const & clock,
        std::int32_t canvas_extent = 32) {
    using TData = Neuralyzer::TypeTraits::element_type_t<DerivedT>;
    auto builder = DerivedT::builder();
    builder.reserve(samples.size());
    for (FuzzSamplePayload const & s: samples) {
        builder.append(
                TimeFrameIndex{std::clamp<std::int64_t>(s.time_offset, 0, 560)},
                synthesizeRaggedPayloadFromSample<TData>(s, canvas_extent));
    }
    auto obj = std::move(builder).build(clock);
    if constexpr (Neuralyzer::TypeTraits::SpatialContainer<DerivedT>) {
        obj->setImageSize(ImageSize{.width = canvas_extent, .height = canvas_extent});
    }
    return obj;
}

/**
 * @brief Materialize a `DataTypeVariant` (across all 8 non-media container types, including dense/sparse
 *        analog, disjoint/overlapping intervals, all 4 ragged containers, and all 5 `TensorData`
 *        row/storage representations) from @p spec.
 */
[[nodiscard]] DataTypeVariant buildFuzzContainer(FuzzContainerSpec const & spec);

/**
 * @brief Draw a randomized `FuzzContainerSpec` for @p data_type from @p rng.
 */
[[nodiscard]] FuzzContainerSpec makeRandomContainerSpec(
        DM_DataType data_type,
        std::mt19937_64 & rng,
        std::size_t max_samples = 12);

/**
 * @brief Draw and materialize a randomized `DataTypeVariant` for @p data_type from @p rng.
 */
[[nodiscard]] DataTypeVariant makeRandomContainerVariant(
        DM_DataType data_type,
        std::mt19937_64 & rng,
        std::size_t max_samples = 12);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_DATA_BUILDERS_HPP

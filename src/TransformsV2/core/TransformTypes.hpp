/**
 * @file TransformTypes.hpp
 * @brief Closed value-type sum types for single-element and contiguous-batch step dispatch
 *
 * Defines `ElementVariant` and its parallel `BatchVariant` (`std::vector<T>` for each element
 * alternative) used by `IParamExecutor` and `TransformPipeline` to chain heterogeneous element
 * and time-grouped transform steps without per-element `std::any` heap allocations. Every scalar,
 * temporal, or 2D geometric value type in `ElementVariant` has a matching contiguous vector entry
 * in `BatchVariant` so L1-chunked batch executors can swap buffers in place.
 *
 * @note Owns only pure element/batch payload variants (including lightweight `EntityId` handles);
 *       container storage and `ProvenanceDag` index mappings live in `DataObjects` and `Entity`.
 */
#ifndef NEURALYZER_V2_TRANSFORM_TYPES_HPP
#define NEURALYZER_V2_TRANSFORM_TYPES_HPP

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityId.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <variant>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Empty parameter tag struct for stateless transforms that take no configuration.
 */
struct NoParams {};

/**
 * @brief Variant type for single elements in an element-level transform pipeline.
 *
 * Includes `float` first for cheap default construction, temporal coordinate and identity
 * primitives (`TimeFrameIndex`, `ClockTicks`, `ClockTicksInterval`, `EntityId`), and 2D spatial
 * primitives (`Point2D<float>`, `Line2D`, `Mask2D`).
 */
using ElementVariant = std::variant<
        float,
        TimeFrameIndex,
        ClockTicks,
        ClockTicksInterval,
        EntityId,
        Point2D<float>,
        Line2D,
        Mask2D>;

/**
 * @brief Variant type for contiguous element batches in L1-chunked and time-grouped steps.
 *
 * Mirrors `ElementVariant` 1-to-1 with `std::vector<T>` alternatives so `TypedParamExecutor`
 * and time-grouped transforms can pass `std::span<T const>` with zero per-element boxing.
 */
using BatchVariant = std::variant<
        std::vector<float>,
        std::vector<TimeFrameIndex>,
        std::vector<ClockTicks>,
        std::vector<ClockTicksInterval>,
        std::vector<EntityId>,
        std::vector<Point2D<float>>,
        std::vector<Line2D>,
        std::vector<Mask2D>>;

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TRANSFORM_TYPES_HPP

/**
 * @file ImputeShortGaps.hpp
 * @brief Explicit physical `ClockTicks` temporal imputation with `PiecewiseRunMap` provenance
 *
 * Bridges short physical `ClockTicks` gaps (missing `TimeFrameIndex` slots in sparse containers
 * and optional interior non-finite/`NaN` runs in dense or sparse containers) for both
 * `AnalogTimeSeries` and 2D `TensorData` while leaving long gaps (`> max_bridge_ticks`) and
 * leading/trailing missing spans untouched. Every execution produces an exact `PiecewiseRunMap`
 * separating 100%-observed output runs (`runs()`) from simulated samples (`outliers()` mapped to
 * the exact bracketing source observations that contributed to each bridge), with zero per-sample
 * metadata overhead on container payloads.
 *
 * @note Does not perform downstream uncertainty propagation or statistical bridge-variance
 *       sampling; those consumers inspect the emitted `PiecewiseRunMap::outliers()` on the
 *       committed provenance `OpNode`.
 */
#ifndef NEURALYZER_V2_IMPUTE_SHORT_GAPS_HPP
#define NEURALYZER_V2_IMPUTE_SHORT_GAPS_HPP

#include "Entity/Lineage/IndexMappings.hpp"

#include <rfl/Validator.hpp>
#include <rfl/comparisons.hpp>

#include <cstdint>
#include <memory>

class AnalogTimeSeries;
class TensorData;
struct ParameterSchema;

namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Interpolation kernel used to reconstruct samples inside short physical `ClockTicks` gaps.
 */
enum class TemporalImputationMethod {
    Linear,       ///< Linear interpolation in physical `ClockTicks` between bracketing observations
    ZeroOrderHold,///< Causal forward-fill from the left bracketing observation (zero lookahead)
    Nearest,      ///< Nearest bracketing observation in physical `ClockTicks` (ties choose left)
    CubicSpline   ///< Local shape-preserving PCHIP cubic Hermite interpolation (up to 4 local brackets)
};

/**
 * @brief Parameters for explicit temporal imputation of short `ClockTicks` gaps and `NaN` runs.
 *
 * Example JSON:
 * ```json
 * {
 *   "method": "Linear",
 *   "max_bridge_ticks": 0,
 *   "impute_nan_values": true
 * }
 * ```
 */
struct ImputeShortGapsParams {
    /// Interpolation method applied across eligible short gaps
    TemporalImputationMethod method = TemporalImputationMethod::Linear;

    /// Maximum physical `ClockTicks` gap to bridge (`0` = automatic up to `2x` clock nominal step)
    rfl::Validator<std::int64_t, rfl::Minimum<0>> max_bridge_ticks = 0;

    /// Also impute interior finite-spaced `NaN`/non-finite runs (e.g., sparse columns in `TensorData`)
    bool impute_nan_values = true;
};

/**
 * @brief Result bundle pairing an imputed `AnalogTimeSeries` with its exact `PiecewiseRunMap`.
 */
struct ImputationExecutionResult {
    std::shared_ptr<AnalogTimeSeries> series;
    Neuralyzer::Entity::Lineage::PiecewiseRunMap provenance_map;
};

/**
 * @brief Result bundle pairing an imputed 2D `TensorData` with its exact row-level `PiecewiseRunMap`.
 */
struct TensorImputationExecutionResult {
    std::shared_ptr<TensorData> tensor;
    Neuralyzer::Entity::Lineage::PiecewiseRunMap provenance_map;
};

/**
 * @brief Annotate the `ParameterSchema` for `ImputeShortGapsParams` with display names and tooltips.
 */
void annotateImputeShortGapsSchema(ParameterSchema & schema);

/**
 * @brief Impute short physical `ClockTicks` gaps and optional `NaN` runs in an `AnalogTimeSeries`,
 *        returning both the output series and its exact `PiecewiseRunMap` provenance.
 *
 * @param input Input analog time series (dense or sparse, with optional `TimeFrame`)
 * @param params Imputation method, bridge threshold in `ClockTicks`, and `NaN`-run policy
 * @param ctx Compute context for progress and cancellation
 * @return Result bundle containing the imputed series (or `nullptr` if empty/cancelled) and
 *         its `PiecewiseRunMap` (`runs()` = observed, `outliers()` = simulated brackets)
 */
[[nodiscard]] ImputationExecutionResult imputeShortGapsWithProvenance(
        AnalogTimeSeries const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx);

/**
 * @brief Container transform wrapper (`AnalogTimeSeries -> AnalogTimeSeries`) for `ImputeShortGaps`.
 *
 * When `ctx.output_mapping != nullptr`, populates `*ctx.output_mapping` with the exact
 * `PiecewiseRunMap` emitted by `imputeShortGapsWithProvenance`.
 */
[[nodiscard]] std::shared_ptr<AnalogTimeSeries> imputeShortGaps(
        AnalogTimeSeries const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx);

/**
 * @brief Impute short physical `ClockTicks` gaps and per-column interior `NaN` runs in a 2D
 *        `TensorData`, returning both the output tensor and its row-level `PiecewiseRunMap`.
 *
 * For `RowType::TimeFrameIndex`, inserts missing integer `TimeFrameIndex` rows across short gaps
 * and imputes per-column interior `NaN` runs independently in column-major order. For
 * `RowType::Ordinal`, preserves row count and imputes interior per-column `NaN` runs using
 * ordinal index spacing. Non-temporal row axes (`RowType::Interval`, `RowType::EntityId`) pass
 * through 1:1 unchanged with an identity provenance run.
 *
 * @param input Input 2D `TensorData`
 * @param params Imputation method, bridge threshold in `ClockTicks`, and `NaN`-run policy
 * @param ctx Compute context for progress and cancellation
 * @return Result bundle containing the imputed `TensorData` (or `nullptr` if empty, non-2D, or
 *         cancelled) and its row-level `PiecewiseRunMap`
 */
[[nodiscard]] TensorImputationExecutionResult tensorImputeShortGapsWithProvenance(
        TensorData const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx);

/**
 * @brief Container transform wrapper (`TensorData -> TensorData`) for `TensorImputeShortGaps`.
 *
 * When `ctx.output_mapping != nullptr`, populates `*ctx.output_mapping` with the exact row-level
 * `PiecewiseRunMap` emitted by `tensorImputeShortGapsWithProvenance`.
 */
[[nodiscard]] std::shared_ptr<TensorData> tensorImputeShortGaps(
        TensorData const & input,
        ImputeShortGapsParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_IMPUTE_SHORT_GAPS_HPP

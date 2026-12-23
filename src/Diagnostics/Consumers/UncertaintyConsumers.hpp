/**
 * @file UncertaintyConsumers.hpp
 * @brief Statistical summary extractors and 2D TensorData materialization over PropagatedUncertainty.
 *
 * Implements the consumer half of the representation-vs-summary split: each function dispatches
 * exhaustively over `PropagatedUncertainty` via `std::visit`, reading 3D `TensorData` cubes
 * directly through contiguous storage spans and returning `std::nullopt` when a requested
 * statistic is unsupported by the representation or when input arguments fail validation.
 *
 * @note Owns only pure statistical reduction and summary table materialization over
 *       `PropagatedUncertainty`; does not run provenance replay, mutate `DataManager`, or
 *       perform file serialization.
 */

#ifndef NEURALYZER_DIAGNOSTICS_CONSUMERS_UNCERTAINTY_CONSUMERS_HPP
#define NEURALYZER_DIAGNOSTICS_CONSUMERS_UNCERTAINTY_CONSUMERS_HPP

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace Neuralyzer::Diagnostics {

/**
 * @brief Per-row nominal baseline and lower/upper uncertainty bounds for a single feature column.
 */
struct BoundsSummary {
    std::vector<float> nominal;///< Length N_rows
    std::vector<float> lower;  ///< Length N_rows
    std::vector<float> upper;  ///< Length N_rows
    double confidence_level = 0.95;
};

/**
 * @brief Extract per-row nominal values and confidence bounds for @p feature_col.
 *
 * For `EnsembleTensor`, computes empirical type-7 linear-interpolated quantiles at
 * `[(1 - confidence_level) / 2, (1 + confidence_level) / 2]` across finite draws per row
 * (ignoring isolated non-finite draws; emitting `NaN` when zero finite draws exist for a row).
 *
 * @param uncertainty Valid propagated uncertainty variant.
 * @param feature_col 0-based column index along the feature axis (`[0, numFeatures(uncertainty))`).
 * @param confidence_level Requested coverage probability strictly inside `(0, 1)`.
 * @return Populated `BoundsSummary`, or `std::nullopt` if `uncertainty` is invalid, `feature_col`
 *         is out of range, or `confidence_level` is non-finite / outside `(0, 1)`.
 *
 * @pre `isValid(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `feature_col < numFeatures(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `0.0 < confidence_level && confidence_level < 1.0` (enforcement: returns `std::nullopt` otherwise)
 * @post When returned, `nominal.size() == lower.size() == upper.size() == numRows(uncertainty)`.
 */
[[nodiscard]] std::optional<BoundsSummary> extractBounds(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0,
        double confidence_level = 0.95);

/**
 * @brief Extract per-row standard error (standard deviation across draws) for @p feature_col.
 *
 * For `EnsembleTensor`, computes sample standard deviation (`ddof = 1`) via Welford's algorithm
 * across finite draws per row, emitting `NaN` for any row with fewer than 2 finite draws.
 *
 * @param uncertainty Valid propagated uncertainty variant.
 * @param feature_col 0-based column index along the feature axis.
 * @return Vector of length `numRows(uncertainty)`, or `std::nullopt` if `uncertainty` is invalid
 *         or `feature_col` is out of range.
 *
 * @pre `isValid(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `feature_col < numFeatures(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 */
[[nodiscard]] std::optional<std::vector<float>> extractStandardError(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0);

/**
 * @brief Estimate per-row nonlinear bias `E[f(X)] - f(E[X])` for @p feature_col.
 *
 * For `EnsembleTensor`, computes `mean(finite draws) - nominal` per row (emitting `NaN` if a row
 * has zero finite draws or a non-finite nominal value). Representations that do not carry a
 * distribution return `std::nullopt`.
 *
 * @param uncertainty Valid propagated uncertainty variant.
 * @param feature_col 0-based column index along the feature axis.
 * @return Vector of length `numRows(uncertainty)`, or `std::nullopt` if `uncertainty` is invalid,
 *         `feature_col` is out of range, or the active representation cannot estimate bias.
 *
 * @pre `isValid(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `feature_col < numFeatures(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 */
[[nodiscard]] std::optional<std::vector<float>> estimateBias(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0);

/**
 * @brief Materialize a standard 2D `TensorData` summary table for @p feature_col.
 *
 * Builds a 2D `TensorData` with columns `["nominal", "lower", "upper", "sd"]`, appending `"bias"`
 * when `estimateBias(uncertainty, feature_col)` returns a value. Preserves the nominal tensor's
 * exact `RowDescriptor` (`TimeFrameIndex`, `Interval`, `EntityId`, or `Ordinal`) and `TimeFrame`.
 *
 * @param uncertainty Valid propagated uncertainty variant.
 * @param feature_col 0-based column index along the feature axis.
 * @param confidence_level Requested coverage probability strictly inside `(0, 1)`.
 * @return Newly constructed 2D `TensorData`, or `std::nullopt` on validation failure.
 *
 * @pre `isValid(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `feature_col < numFeatures(uncertainty)` (enforcement: returns `std::nullopt` otherwise)
 * @pre `0.0 < confidence_level && confidence_level < 1.0` (enforcement: returns `std::nullopt` otherwise)
 */
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> materializeSummaryTensor2D(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0,
        double confidence_level = 0.95);

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_CONSUMERS_UNCERTAINTY_CONSUMERS_HPP

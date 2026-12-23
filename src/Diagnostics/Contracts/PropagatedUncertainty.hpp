/**
 * @file PropagatedUncertainty.hpp
 * @brief Lightweight variant contract representing propagated uncertainty backed by 3D TensorData.
 *
 * Separates how variability is represented (propagated draw cubes, linearized interval bounds,
 * and nominal baselines) from the downstream consumers that summarize bounds, spread, or bias.
 * Every variant member pairs a 3D `TensorData` cube shaped `[K_slices, N_rows, C_features]` with
 * a 2D nominal `TensorData` shaped `[N_rows, C_features]` that owns row semantics (`RowDescriptor`)
 * and `TimeFrame` metadata, so standard tensor storage and serialization work without custom
 * uncertainty containers.
 *
 * `TensorData` is forward-declared here to keep header compile costs minimal across downstream
 * consumers; helper implementations live out of line in `PropagatedUncertainty.cpp`.
 *
 * @note Owns only value-type data contracts and structural validation helpers over `TensorData`;
 *       does not depend on provenance replay, container registries, or presentation layers.
 */

#ifndef NEURALYZER_DIAGNOSTICS_CONTRACTS_PROPAGATED_UNCERTAINTY_HPP
#define NEURALYZER_DIAGNOSTICS_CONTRACTS_PROPAGATED_UNCERTAINTY_HPP

#include <cstddef>
#include <memory>
#include <variant>

class TensorData;

namespace Neuralyzer::Diagnostics {

/**
 * @brief Distribution of K propagated draws (e.g., Monte Carlo, quasi-Monte Carlo, bootstrap).
 *
 * `draws` has 3D shape `[K_draws, N_rows, C_features]` (backed by Armadillo cube layout
 * `(N_rows, C_features, K_draws)` so each `(draw, feature)` column is contiguous `float[N_rows]`).
 * `nominal` has 2D shape `[N_rows, C_features]` and carries the authoritative `RowDescriptor`
 * and `TimeFrame` for the summarized rows.
 */
struct EnsembleTensor {
    /// 3D TensorData with shape [K_draws, N_rows, C_features]
    std::shared_ptr<TensorData const> draws;

    /// 2D nominal TensorData with shape [N_rows, C_features] carrying RowDescriptor and TimeFrame
    std::shared_ptr<TensorData const> nominal;

    /// Count of non-finite / degenerate cells or draws observed during propagation
    std::size_t n_degenerate_draws = 0;
};

/**
 * @brief Endpoint-only confidence bounds produced by linearized or interval propagation.
 *
 * `bounds` has 3D shape `[3, N_rows, C_features]` with slices:
 * - slice 0: nominal point estimate
 * - slice 1: lower bound at `nominal_confidence_level`
 * - slice 2: upper bound at `nominal_confidence_level`
 *
 * Because only symmetric/endpoint bounds are carried (not a full draw distribution), downstream
 * bias consumers cannot estimate nonlinear mean shift and return `std::nullopt`.
 */
struct IntervalTensor {
    /// 3D TensorData with shape [3, N_rows, C_features]: slice 0 = nominal, 1 = lower, 2 = upper
    std::shared_ptr<TensorData const> bounds;

    /// 2D nominal TensorData with shape [N_rows, C_features] carrying RowDescriptor and TimeFrame
    std::shared_ptr<TensorData const> nominal;

    /// Coverage probability associated with `[lower, upper]` (strictly inside `(0, 1)`)
    double nominal_confidence_level = 0.95;
};

/**
 * @brief Discriminated union of propagated uncertainty representations.
 *
 * Consumers dispatch exhaustively via `std::visit` so each representation only answers
 * statistical questions that are mathematically valid for its structure.
 */
using PropagatedUncertainty = std::variant<EnsembleTensor, IntervalTensor>;

/**
 * @brief Check whether an `EnsembleTensor` satisfies non-null and shape-alignment invariants.
 *
 * @param ensemble Ensemble representation to validate.
 * @return true iff `draws` is 3D `[K, N, C]` (`K >= 1, N >= 1, C >= 1`), `nominal` is 2D `[N, C]`,
 *         and their row/feature counts match.
 */
[[nodiscard]] bool isValid(EnsembleTensor const & ensemble) noexcept;

/**
 * @brief Check whether an `IntervalTensor` satisfies non-null, 3-slice shape, and coverage invariants.
 *
 * @param interval Interval representation to validate.
 * @return true iff `bounds` is 3D `[3, N, C]` (`N >= 1, C >= 1`), `nominal` is 2D `[N, C]`,
 *         row/feature counts match, and `nominal_confidence_level` is finite and in `(0, 1)`.
 */
[[nodiscard]] bool isValid(IntervalTensor const & interval) noexcept;

/**
 * @brief Check whether a `PropagatedUncertainty` variant satisfies its structural invariants.
 */
[[nodiscard]] bool isValid(PropagatedUncertainty const & uncertainty) noexcept;

/**
 * @brief Access the 2D nominal `TensorData` (`[N_rows, C_features]`) owned by the variant.
 */
[[nodiscard]] std::shared_ptr<TensorData const> nominalTensor(
        PropagatedUncertainty const & uncertainty) noexcept;

/**
 * @brief Access the raw 3D `TensorData` cube (`[K_slices, N_rows, C_features]`) owned by the variant.
 */
[[nodiscard]] std::shared_ptr<TensorData const> rawCubeTensor(
        PropagatedUncertainty const & uncertainty) noexcept;

/**
 * @brief Return the number of rows (`N_rows`) if valid, or `0` otherwise.
 */
[[nodiscard]] std::size_t numRows(PropagatedUncertainty const & uncertainty) noexcept;

/**
 * @brief Return the number of feature columns (`C_features`) if valid, or `0` otherwise.
 */
[[nodiscard]] std::size_t numFeatures(PropagatedUncertainty const & uncertainty) noexcept;

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_CONTRACTS_PROPAGATED_UNCERTAINTY_HPP

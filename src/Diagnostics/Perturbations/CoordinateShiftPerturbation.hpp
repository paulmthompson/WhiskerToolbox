/**
 * @file CoordinateShiftPerturbation.hpp
 * @brief Deterministic per-axis coordinate-shift perturbation helpers for finite-difference propagation.
 *
 * Applies a uniform deterministic offset `delta` along a single coordinate axis of a detached
 * root container (`PointData` x/y axes, `AnalogTimeSeries` scalar axis, or a single column of a
 * 2D `TensorData`) so first-order sensitivity and Delta-method propagators can estimate local
 * partial derivatives without random sampling or `EntityRegistry` slot allocations.
 *
 * @note Owns only stateless single-container deterministic coordinate shifts; does not own
 *       provenance traversal, finite-difference aggregation, or `PropagatedUncertainty` assembly.
 */

#ifndef NEURALYZER_DIAGNOSTICS_PERTURBATIONS_COORDINATE_SHIFT_PERTURBATION_HPP
#define NEURALYZER_DIAGNOSTICS_PERTURBATIONS_COORDINATE_SHIFT_PERTURBATION_HPP

#include <cstddef>
#include <expected>
#include <memory>
#include <string>

class AnalogTimeSeries;
class PointData;
class TensorData;

namespace Neuralyzer::Diagnostics {

/**
 * @brief Parameters specifying a single deterministic coordinate-axis shift.
 */
struct CoordinateShiftParams {
    std::size_t axis = 0;///< 0-based coordinate axis (`PointData`: 0=x, 1=y; `TensorData`: column index)
    float delta = 0.0f;  ///< Finite additive offset applied along `axis`
};

/**
 * @brief Create a detached `PointData` copy with `delta` added to `x` (`axis == 0`) or `y` (`axis == 1`).
 *
 * Preserves timestamps, `TimeFrame`, and `ImageSize` while allocating zero `EntityId` slots.
 *
 * @pre `params.axis < 2` and `params.delta` is finite (enforcement: returns `std::unexpected`)
 */
[[nodiscard]] std::expected<std::shared_ptr<PointData>, std::string>
shiftPointDataAxis(
        PointData const & src,
        CoordinateShiftParams params);

/**
 * @brief Create a detached `AnalogTimeSeries` copy with `delta` added to every sample.
 *
 * Shares `TimeIndexStorage` and `TimeFrame` in O(1).
 *
 * @pre `params.axis == 0` and `params.delta` is finite (enforcement: returns `std::unexpected`)
 */
[[nodiscard]] std::expected<std::shared_ptr<AnalogTimeSeries>, std::string>
shiftAnalogAxis(
        AnalogTimeSeries const & src,
        CoordinateShiftParams params);

/**
 * @brief Create a detached 2D `TensorData` copy with `delta` added to column `params.axis`.
 *
 * Preserves `RowDescriptor`, column names, and `TimeFrame`.
 *
 * @pre `src.ndim() == 2 && src.numRows() > 0 && params.axis < src.numColumns()` (enforcement: returns `std::unexpected`)
 * @pre `params.delta` is finite (enforcement: returns `std::unexpected`)
 */
[[nodiscard]] std::expected<std::shared_ptr<TensorData>, std::string>
shiftTensor2DColumn(
        TensorData const & src,
        CoordinateShiftParams params);

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_PERTURBATIONS_COORDINATE_SHIFT_PERTURBATION_HPP

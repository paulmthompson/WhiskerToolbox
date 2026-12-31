/**
 * @file GaussianPerturbation.hpp
 * @brief Focused per-container isotropic Gaussian additive perturbation helpers and noise-model contract.
 *
 * Isolates how additive Gaussian measurement noise is sampled and applied to detached root
 * containers (`PointData`, `AnalogTimeSeries`, 2D `TensorData`) so provenance replay and
 * propagation strategies remain decoupled from container-specific noise semantics. Every helper
 * constructs a detached in-memory copy with zero `EntityRegistry` slot allocations.
 *
 * @note Owns only stateless single-container Gaussian perturbation functions and the
 *       `RootNoiseModel` value descriptor; does not own provenance traversal, PRNG draw schedules,
 *       or `PropagatedUncertainty` aggregation.
 */

#ifndef NEURALYZER_DIAGNOSTICS_PERTURBATIONS_GAUSSIAN_PERTURBATION_HPP
#define NEURALYZER_DIAGNOSTICS_PERTURBATIONS_GAUSSIAN_PERTURBATION_HPP

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <variant>

class AnalogTimeSeries;
class PointData;
class TensorData;

namespace Neuralyzer::Diagnostics {

/**
 * @brief Isotropic additive Gaussian measurement noise model (`N(0, sd^2)` plus optional shared offset).
 */
struct IsotropicGaussianNoise {
    /// Independent per-sample / per-frame coordinate standard deviation in native container units (must be >= 0).
    double sd = 0.0;

    /// Shared once-per-realization offset standard deviation broadcast across all frames per axis (must be >= 0).
    double shared_offset_sd = 0.0;
};

/**
 * @brief Discriminated union of supported root-input noise models.
 */
using RootNoiseModel = std::variant<IsotropicGaussianNoise>;

/**
 * @brief Parameters controlling a single deterministic isotropic Gaussian perturbation pass.
 */
struct GaussianDrawParams {
    double sd = 0.0;              ///< Independent per-sample standard deviation (finite, >= 0.0)
    double shared_offset_sd = 0.0;///< Shared once-per-axis offset standard deviation (finite, >= 0.0)
    std::uint64_t seed = 0;       ///< Deterministic PRNG seed for this draw
};

/**
 * @brief Create a detached `PointData` copy with independent `N(0, sd^2)` noise and optional shared
 *        session offset `N(0, shared_offset_sd^2)` added to `(x, y)`.
 *
 * Preserves timestamps, `TimeFrame`, and `ImageSize` while allocating zero `EntityId` slots.
 *
 * @pre `params.sd` and `params.shared_offset_sd` are finite and `>= 0.0` (enforcement: returns `std::unexpected` otherwise)
 */
[[nodiscard]] std::expected<std::shared_ptr<PointData>, std::string>
perturbPointDataIsotropicGaussian(
        PointData const & src,
        GaussianDrawParams params);

/**
 * @brief Create a detached `AnalogTimeSeries` copy with i.i.d. `N(0, sd^2)` noise per sample plus
 *        optional shared realization offset `N(0, shared_offset_sd^2)`.
 *
 * Shares `TimeIndexStorage` and `TimeFrame` in O(1).
 *
 * @pre `params.sd` and `params.shared_offset_sd` are finite and `>= 0.0` (enforcement: returns `std::unexpected` otherwise)
 */
[[nodiscard]] std::expected<std::shared_ptr<AnalogTimeSeries>, std::string>
perturbAnalogGaussian(
        AnalogTimeSeries const & src,
        GaussianDrawParams params);

/**
 * @brief Create a detached 2D `TensorData` copy with i.i.d. `N(0, sd^2)` noise per element plus
 *        optional once-per-column shared offset `N(0, shared_offset_sd^2)`.
 *
 * Preserves `RowDescriptor`, column names, and `TimeFrame`.
 *
 * @pre `src.ndim() == 2 && src.numRows() > 0 && src.numColumns() > 0` (enforcement: returns `std::unexpected`)
 * @pre `params.sd` and `params.shared_offset_sd` are finite and `>= 0.0` (enforcement: returns `std::unexpected`)
 */
[[nodiscard]] std::expected<std::shared_ptr<TensorData>, std::string>
perturbTensor2DGaussian(
        TensorData const & src,
        GaussianDrawParams params);

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_PERTURBATIONS_GAUSSIAN_PERTURBATION_HPP

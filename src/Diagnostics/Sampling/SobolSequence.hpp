/**
 * @file SobolSequence.hpp
 * @brief Low-discrepancy quasi-Monte Carlo Sobol sequence generator over the unit hypercube [0, 1)^D.
 *
 * Pure numerical sequence generator with zero schema, JSON, or DataManager dependencies.
 * Used by Diagnostics sensitivity sweeps (e.g., Gotcha 9 pipeline parameter sensitivity auditing)
 * where small sample budgets (K = 16..64) require uniform joint coverage and progressive 2^k
 * refinement without clumping.
 *
 * @see Neuralyzer::Diagnostics::generateSobolPerturbations
 */
#ifndef NEURALYZER_DIAGNOSTICS_SAMPLING_SOBOL_SEQUENCE_HPP
#define NEURALYZER_DIAGNOSTICS_SAMPLING_SOBOL_SEQUENCE_HPP

#include <cstddef>
#include <cstdint>
#include <span>

namespace Neuralyzer::Diagnostics {

/**
 * @brief Evaluate the `dimension`-th coordinate in `[0, 1)` of the `sample_index`-th Sobol point.
 *
 * Uses Joe & Kuo (2008) primitive polynomials over GF(2) and direction numbers for dimensions
 * `0..16`, falling back to irrational Weyl / Kronecker quasi-random coordinates for dimensions
 * `>= 17`.
 *
 * @param sample_index 1-based sequence index (`>= 1` samples interior points; `0` is the origin).
 * @param dimension    0-based coordinate dimension.
 * @param scramble_seed Optional SplitMix64 digital-shift XOR scramble seed (`0` = canonical unscrambled).
 * @return Quasi-random coordinate strictly within `[0.0, 1.0)`.
 * @post `0.0 <= result && result < 1.0`
 */
[[nodiscard]] double sobolCoordinate(
        std::uint32_t sample_index,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t dimension,
        std::uint64_t scramble_seed = 0) noexcept;

/**
 * @brief Populate @p out_coords with the `sample_index`-th `D`-dimensional Sobol point in `[0, 1)^D`.
 *
 * @param sample_index  Sequence index (`>= 1` recommended).
 * @param out_coords    Output buffer of length `D` receiving coordinates in `[0.0, 1.0)`.
 * @param scramble_seed Optional deterministic digital-shift scramble seed (`0` = unscrambled).
 */
void fillSobolPoint(
        std::uint32_t sample_index,
        std::span<double> out_coords,
        std::uint64_t scramble_seed = 0) noexcept;

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_SAMPLING_SOBOL_SEQUENCE_HPP

#ifndef NEURALYZER_V2_REGISTERED_TEMPORAL_TRANSFORMS_HPP
#define NEURALYZER_V2_REGISTERED_TEMPORAL_TRANSFORMS_HPP

/**
 * @file RegisteredTemporalTransforms.hpp
 * @brief Registration declarations for temporal container transforms
 *
 * Declares the explicit registration entry point for `NormalizeDigitalEventSeriesRelative`
 * and `ShiftDigitalEventSeries` along with their `PipelineValueStore` binding applicators.
 *
 * @note Registration occurs automatically via static initialization when
 *       `RegisteredTemporalTransforms.cpp` is linked; calling `registerTemporalTransforms()`
 *       forces linker symbol retention in executables linked without whole-archive flags.
 */

namespace Neuralyzer::Transforms::V2::Temporal {

/**
 * @brief Ensure all temporal container transforms and parameter bindings are registered
 *        with `ElementRegistry`.
 */
void registerTemporalTransforms();

}// namespace Neuralyzer::Transforms::V2::Temporal

#endif// NEURALYZER_V2_REGISTERED_TEMPORAL_TRANSFORMS_HPP

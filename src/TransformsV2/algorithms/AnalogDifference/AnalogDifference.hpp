/**
 * @file AnalogDifference.hpp
 * @brief TransformsV2 container transform that computes backward, central, or
 *        forward differences on an AnalogTimeSeries within contiguous ClockTicks segments.
 *
 * Partitions the input series into gap-free physical `ClockTicks` segments via
 * `SegmentGapPolicy` before computing finite differences, so incomplete windows at
 * interior dropouts/pauses obey `edge_policy` locally without reading across gaps.
 * Supports exact physical `PerClockTick` scaling (default) or discrete `PerSample`
 * index-step scaling.
 *
 * @note Owns finite-difference evaluation only; gap partitioning is delegated to
 *       `GapSegmentsTag` / `TemporalGapSegmentation`, and gap imputation lives in
 *       dedicated upstream transforms.
 */

#ifndef NEURALYZER_V2_ANALOG_DIFFERENCE_HPP
#define NEURALYZER_V2_ANALOG_DIFFERENCE_HPP

#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <rfl/Validator.hpp>
#include <rfl/comparisons.hpp>

#include <memory>

class AnalogTimeSeries;
struct ParameterSchema;
namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Difference method applied to each sample
 */
enum class DifferenceMethod {
    Backward,///< data[i] - data[i - window]
    Central, ///< (data[i + window] - data[i - window]) / (2 * window)
    Forward  ///< data[i + window] - data[i]
};

/**
 * @brief Policy for handling samples where the differencing window is incomplete
 */
enum class DifferenceEdgePolicy {
    Skip,///< Omit samples where the window is incomplete (default)
    NaN, ///< Fill with quiet_NaN()
    Zero,///< Fill with 0
    Clamp///< Clamp missing neighbors to the first/last sample
};

/**
 * @brief Parameters for analog time series differencing (reflect-cpp compatible)
 */
struct AnalogDifferenceParams {
    /// Difference method to apply
    DifferenceMethod method = DifferenceMethod::Backward;

    /// Window lag in index-adjacent samples (must be >= 1)
    rfl::Validator<int, rfl::Minimum<1>> window = 1;

    /// Edge behavior when the window extends beyond segment or series boundaries
    DifferenceEdgePolicy edge_policy = DifferenceEdgePolicy::Skip;

    /// Denominator convention inside each contiguous segment (default: exact physical ClockTicks delta)
    DerivativeScaling scaling = DerivativeScaling::PerClockTick;

    /// Physical ClockTicks gap-splitting policy applied before differencing
    SegmentGapPolicy gap_policy = {};
};

/**
 * @brief Compute backward, central, or forward difference on an AnalogTimeSeries
 *
 * Container signature: AnalogTimeSeries → AnalogTimeSeries
 *
 * Each output sample is anchored at the same TimeFrameIndex as the corresponding
 * input index. With Skip edge policy, boundary samples are omitted from output.
 *
 * @pre params.window >= 1
 *
 * @param input  Input analog time series
 * @param params Differencing parameters
 * @param ctx    Compute context for progress/cancellation
 * @return New AnalogTimeSeries with differenced values, or nullptr on validation
 *         failure or when Skip policy eliminates all samples
 */
[[nodiscard]] auto analogDifference(
        AnalogTimeSeries const & input,
        AnalogDifferenceParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<AnalogTimeSeries>;

/// @brief Annotate ParameterSchema for AnalogDifferenceParams UI hints.
void annotateAnalogDifferenceSchema(ParameterSchema & schema);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_ANALOG_DIFFERENCE_HPP

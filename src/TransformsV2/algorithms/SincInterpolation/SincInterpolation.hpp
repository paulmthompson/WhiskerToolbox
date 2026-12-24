/**
 * @file SincInterpolation.hpp
 * @brief Gap-aware band-limited sinc interpolation (Nyquist upsampling) for `AnalogTimeSeries`
 *
 * Upsamples each contiguous physical `ClockTicks` segment of an `AnalogTimeSeries` independently
 * by an integer factor using a precomputed polyphase windowed-sinc filter bank. Splitting at
 * physical `ClockTicks` gaps keeps boundary extension (`SymmetricExtension` or `ZeroPad`)
 * strictly local to each contiguous segment so sinc ringing never bleeds across dropouts or
 * inter-trial pauses and no fabricated sub-samples are emitted inside gaps.
 *
 * @note Produces upsampled `TimeFrameIndex` coordinates (`t * upsampling_factor` at observed
 *       samples) without attaching the input's low-rate `TimeFrame` when `upsampling_factor > 1`;
 *       binding the output to an upsampled `TimeFrame` is owned by the caller.
 */

#ifndef NEURALYZER_V2_SINC_INTERPOLATION_HPP
#define NEURALYZER_V2_SINC_INTERPOLATION_HPP

#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <memory>

class AnalogTimeSeries;
struct ParameterSchema;
namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Window function type for the sinc kernel
 */
enum class SincWindowType {
    Lanczos,
    Hann,
    Blackman
};

/**
 * @brief Boundary handling mode for segment edge samples
 */
enum class BoundaryMode {
    SymmetricExtension,
    ZeroPad
};

/**
 * @brief Parameters for gap-aware sinc interpolation upsampling.
 *
 * Example JSON:
 * ```json
 * {
 *   "upsampling_factor": 4,
 *   "kernel_half_width": 8,
 *   "window_type": "Lanczos",
 *   "boundary_mode": "SymmetricExtension",
 *   "gap_policy": {
 *     "respect_gaps": true,
 *     "cadence_multiplier": 1.5,
 *     "short_chunk_policy": "FillNaN"
 *   }
 * }
 * ```
 */
struct SincInterpolationParams {
    /// Integer upsampling factor (must be >= 1)
    int upsampling_factor = 1;

    /// Half-width of the sinc kernel in input samples (must be >= 1)
    int kernel_half_width = 8;

    /// Window function applied to the sinc kernel
    SincWindowType window_type = SincWindowType::Lanczos;

    /// Segment-local boundary handling mode at recording ends and gap walls
    BoundaryMode boundary_mode = BoundaryMode::SymmetricExtension;

    /// Physical `ClockTicks` gap splitting policy (isolated 1-sample segments drop under `DropChunk`
    /// and pass through verbatim otherwise)
    SegmentGapPolicy gap_policy = {};
};

/**
 * @brief Annotate the `ParameterSchema` for `SincInterpolationParams` with UI hints and bounds.
 */
void annotateSincInterpolationSchema(ParameterSchema & schema);

/**
 * @brief Apply gap-aware band-limited sinc interpolation to upsample an `AnalogTimeSeries`.
 *
 * Within each contiguous physical `ClockTicks` segment of length `L >= 2`, produces
 * `(L - 1) * factor + 1` output samples:
 *   1. Exact observed positions pass through verbatim (`output = input[s]`, index `t_s * factor`).
 *   2. Fractional sub-sample positions evaluate a normalized polyphase windowed-sinc kernel
 *      clamped strictly to the owning segment via `params.boundary_mode`.
 *   3. Isolated 1-sample segments are omitted under `ShortChunkPolicy::DropChunk` and passed
 *      through verbatim at `t_0 * factor` otherwise.
 *
 * @pre `params.upsampling_factor >= 1 && params.kernel_half_width >= 1`
 *
 * @param input Input analog time series
 * @param params Interpolation and gap-splitting parameters
 * @param ctx Compute context for progress, cancellation, and `DerivedPropertyCache` access
 * @return Shared pointer to a new `AnalogTimeSeries`, or `nullptr` if input is empty,
 *         all segments were dropped, parameters are invalid, or cancelled
 */
std::shared_ptr<AnalogTimeSeries> sincInterpolation(
        AnalogTimeSeries const & input,
        SincInterpolationParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_SINC_INTERPOLATION_HPP

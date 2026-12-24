/**
 * @file AnalogHilbertPhase.hpp
 * @brief Gap-aware Hilbert instantaneous phase and envelope extraction for `AnalogTimeSeries`
 *
 * Computes the discrete-time analytic signal (via FFT, with optional zero-phase Butterworth
 * bandpass pre-filtering and overlap-discard sub-chunking for long recordings) independently
 * over each contiguous physical `ClockTicks` segment returned by `SegmentGapPolicy`. Segmenting
 * at physical gaps prevents spectral ringing and bandpass filter transients from bleeding across
 * acquisition dropouts or inter-trial pauses, while applying `ShortChunkPolicy` to segments too
 * short for valid spectral or filter estimation.
 *
 * @note Does not perform temporal gap imputation or synthesize zero-filled samples inside gaps;
 *       missing spans should be bridged upstream if continuous interpolation is desired.
 */
#ifndef NEURALYZER_V2_ANALOG_HILBERT_PHASE_HPP
#define NEURALYZER_V2_ANALOG_HILBERT_PHASE_HPP

#include "TransformsV2/core/SegmentGapPolicy.hpp"

#include <rfl/Validator.hpp>
#include <rfl/comparisons.hpp>

#include <cstddef>
#include <memory>

class AnalogTimeSeries;
struct ParameterSchema;
namespace Neuralyzer::Transforms::V2 {
struct ComputeContext;
}

namespace Neuralyzer::Transforms::V2::Examples {

/**
 * @brief Parameters for gap-aware Hilbert phase/amplitude extraction.
 *
 * Example JSON:
 * ```json
 * {
 *   "output_type": "phase",
 *   "max_chunk_size": 100000,
 *   "overlap_fraction": 0.25,
 *   "use_windowing": true,
 *   "apply_bandpass_filter": false,
 *   "filter_low_freq": 5.0,
 *   "filter_high_freq": 15.0,
 *   "filter_order": 4,
 *   "sampling_rate": 1000.0,
 *   "gap_policy": {
 *     "respect_gaps": true,
 *     "cadence_multiplier": 1.5,
 *     "short_chunk_policy": "FillNaN"
 *   }
 * }
 * ```
 */
struct AnalogHilbertPhaseParams {
    enum class OutputType {
        phase,
        amplitude
    };

    OutputType output_type = OutputType::phase;

    /// Maximum samples per overlap-discard FFT sub-chunk within a contiguous segment (0 = whole segment)
    size_t max_chunk_size = 100000;

    /// Fraction of overlap between sub-chunks when a segment exceeds `max_chunk_size` (clamped to [0.0, 0.5])
    rfl::Validator<double, rfl::Minimum<0.0>> overlap_fraction = 0.25;

    /// Apply a Hann window to each sub-chunk during overlap-discard processing to reduce edge artifacts
    bool use_windowing = true;

    /// Whether to apply zero-phase Butterworth bandpass filtering before the Hilbert transform
    bool apply_bandpass_filter = false;

    /// Bandpass filter low cutoff frequency in Hz
    rfl::Validator<double, rfl::Minimum<0.0>> filter_low_freq = 5.0;

    /// Bandpass filter high cutoff frequency in Hz
    rfl::Validator<double, rfl::Minimum<0.0>> filter_high_freq = 15.0;

    /// Butterworth filter order (1-8)
    rfl::Validator<int, rfl::Minimum<1>> filter_order = 4;

    /// Sampling rate in Hz used when `apply_bandpass_filter` is enabled
    rfl::Validator<double, rfl::Minimum<0.0>> sampling_rate = 1000.0;

    /// Physical `ClockTicks` gap splitting and short-chunk handling policy
    SegmentGapPolicy gap_policy = {};
};

/**
 * @brief Annotate the `ParameterSchema` for `AnalogHilbertPhaseParams` with UI hints and ranges.
 */
void annotateAnalogHilbertPhaseSchema(ParameterSchema & schema);

/**
 * @brief Calculate instantaneous phase or amplitude using a gap-aware Hilbert transform.
 *
 * Container signature: `AnalogTimeSeries -> AnalogTimeSeries`.
 *
 * Each contiguous physical `ClockTicks` segment (and each finite sub-run within a segment
 * containing non-finite samples) is transformed independently via FFT analytic-signal
 * construction. Segments shorter than the minimum viable length (`2` samples unfiltered, or
 * `2 * filter_order + 1` samples when bandpass filtering is enabled) follow
 * `params.gap_policy.short_chunk_policy` (`FillNaN`, `FillZero`, or `DropChunk`).
 *
 * @param input Input analog time series
 * @param params Hilbert transform and gap-splitting parameters
 * @param ctx Compute context for progress, cancellation, and `DerivedPropertyCache` access
 * @return Shared pointer to an `AnalogTimeSeries` containing phase in `[-pi, pi]` or
 *         non-negative envelope amplitude (empty series if input is empty, invalid, or cancelled)
 */
std::shared_ptr<AnalogTimeSeries> analogHilbertPhase(
        AnalogTimeSeries const & input,
        AnalogHilbertPhaseParams const & params,
        ComputeContext const & ctx);

}// namespace Neuralyzer::Transforms::V2::Examples

#endif// NEURALYZER_V2_ANALOG_HILBERT_PHASE_HPP

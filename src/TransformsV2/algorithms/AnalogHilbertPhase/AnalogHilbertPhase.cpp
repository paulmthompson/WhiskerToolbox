/**
 * @file AnalogHilbertPhase.cpp
 * @brief Gap-aware Hilbert phase and amplitude transform implementation over `ClockTicks` segments.
 */
#include "AnalogHilbertPhase.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"
#include "utils/filter/FilterFactory.hpp"

#include <armadillo>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

[[nodiscard]] std::size_t minRequiredSegmentLength(AnalogHilbertPhaseParams const & params) noexcept {
    if (!params.apply_bandpass_filter) {
        return 2U;
    }
    int const order = std::clamp(params.filter_order.value(), 1, 8);
    return static_cast<std::size_t>(order) * 2U + 1U;
}

[[nodiscard]] std::unique_ptr<IFilter> createValidatedBandpassFilter(
        AnalogHilbertPhaseParams const & params,
        bool & invalid_config) {
    invalid_config = false;
    if (!params.apply_bandpass_filter) {
        return nullptr;
    }

    double const low = params.filter_low_freq.value();
    double const high = params.filter_high_freq.value();
    double const fs = params.sampling_rate.value();
    int const order = params.filter_order.value();

    if (!std::isfinite(low) || !std::isfinite(high) || !std::isfinite(fs) ||
        low <= 0.0 || high <= low || fs <= 0.0 || high >= fs * 0.5 ||
        order < 1 || order > 8) {
        spdlog::warn(
                "analogHilbertPhase: invalid bandpass configuration (low={}, high={}, fs={}, order={})",
                low,
                high,
                fs,
                order);
        invalid_config = true;
        return nullptr;
    }

    switch (order) {
        case 1:
            return FilterFactory::createButterworthBandpass<1>(low, high, fs, true);
        case 2:
            return FilterFactory::createButterworthBandpass<2>(low, high, fs, true);
        case 3:
            return FilterFactory::createButterworthBandpass<3>(low, high, fs, true);
        case 4:
            return FilterFactory::createButterworthBandpass<4>(low, high, fs, true);
        case 5:
            return FilterFactory::createButterworthBandpass<5>(low, high, fs, true);
        case 6:
            return FilterFactory::createButterworthBandpass<6>(low, high, fs, true);
        case 7:
            return FilterFactory::createButterworthBandpass<7>(low, high, fs, true);
        case 8:
            return FilterFactory::createButterworthBandpass<8>(low, high, fs, true);
        default:
            invalid_config = true;
            return nullptr;
    }
}

void applyHilbertSpan(
        std::span<float const> signal,
        std::span<float> out,
        AnalogHilbertPhaseParams::OutputType output_type,
        bool apply_window,
        IFilter * filter) {
    std::size_t const n = signal.size();
    if (n == 0U) {
        return;
    }

    arma::vec arma_signal(static_cast<arma::uword>(n));
    if (filter != nullptr) {
        std::vector<float> filtered(signal.begin(), signal.end());
        filter->reset();
        filter->process(std::span<float>(filtered.data(), filtered.size()));
        for (std::size_t i = 0U; i < n; ++i) {
            arma_signal(static_cast<arma::uword>(i)) = static_cast<double>(filtered[i]);
        }
    } else {
        for (std::size_t i = 0U; i < n; ++i) {
            arma_signal(static_cast<arma::uword>(i)) = static_cast<double>(signal[i]);
        }
    }

    if (apply_window && n > 1U) {
        double const denom = static_cast<double>(n - 1U);
        double const two_pi = 2.0 * std::numbers::pi;
        for (std::size_t i = 0U; i < n; ++i) {
            double const w = 0.5 * (1.0 - std::cos((two_pi * static_cast<double>(i)) / denom));
            arma_signal(static_cast<arma::uword>(i)) *= w;
        }
    }

    arma::cx_vec spectrum = arma::fft(arma_signal).eval();
    arma::uword const len = spectrum.n_elem;

    // Discrete-time analytic signal (Marple 1999):
    // DC (0) and even-length Nyquist (len/2) stay at weight 1; positive frequencies double;
    // negative frequencies are zeroed.
    if ((len & 1U) == 0U) {
        arma::uword const nyquist = len / 2U;
        for (arma::uword i = 1U; i < nyquist; ++i) {
            spectrum(i) *= 2.0;
        }
        for (arma::uword i = nyquist + 1U; i < len; ++i) {
            spectrum(i) = std::complex<double>(0.0, 0.0);
        }
    } else {
        arma::uword const pos_end = (len + 1U) / 2U;
        for (arma::uword i = 1U; i < pos_end; ++i) {
            spectrum(i) *= 2.0;
        }
        for (arma::uword i = pos_end; i < len; ++i) {
            spectrum(i) = std::complex<double>(0.0, 0.0);
        }
    }

    arma::cx_vec const analytic = arma::ifft(spectrum).eval();
    if (output_type == AnalogHilbertPhaseParams::OutputType::phase) {
        for (std::size_t i = 0U; i < n; ++i) {
            auto const & z = analytic(static_cast<arma::uword>(i));
            out[i] = static_cast<float>(std::atan2(z.imag(), z.real()));
        }
    } else {
        for (std::size_t i = 0U; i < n; ++i) {
            auto const & z = analytic(static_cast<arma::uword>(i));
            out[i] = static_cast<float>(std::hypot(z.real(), z.imag()));
        }
    }
}

[[nodiscard]] bool transformFiniteRun(
        std::span<float const> run,
        std::span<float> out,
        AnalogHilbertPhaseParams const & params,
        std::size_t min_len,
        IFilter * filter,
        ComputeContext const & ctx) {
    std::size_t const n = run.size();
    std::size_t const max_chunk = params.max_chunk_size;

    if (max_chunk == 0U || n <= max_chunk) {
        if (ctx.shouldCancel()) {
            return false;
        }
        applyHilbertSpan(run, out, params.output_type, /*apply_window=*/false, filter);
        return true;
    }

    std::size_t const chunk_sz = std::max(min_len, max_chunk);
    double const clamped_ovl = std::clamp(params.overlap_fraction.value(), 0.0, 0.5);
    std::size_t const overlap_sz = std::min(
            static_cast<std::size_t>(static_cast<double>(chunk_sz) * clamped_ovl),
            chunk_sz - 1U);
    std::size_t const step_sz = std::max<std::size_t>(1U, chunk_sz - overlap_sz);
    std::size_t const edge_discard = overlap_sz / 2U;

    std::vector<float> sub_out(chunk_sz);
    std::size_t written = 0U;

    for (std::size_t start = 0U; start < n; start += step_sz) {
        if (ctx.shouldCancel()) {
            return false;
        }

        std::size_t end = std::min(start + chunk_sz, n);
        if ((end - start) < min_len && n >= chunk_sz) {
            start = n - chunk_sz;
            end = n;
        }
        std::size_t const sub_len = end - start;
        std::span<float> const sub_span(sub_out.data(), sub_len);

        applyHilbertSpan(
                run.subspan(start, sub_len),
                sub_span,
                params.output_type,
                params.use_windowing,
                filter);

        std::size_t const valid_begin = (written > start) ? (written - start) : 0U;
        std::size_t const valid_end =
                (end < n)
                        ? std::max(valid_begin, (sub_len > edge_discard) ? (sub_len - edge_discard) : sub_len)
                        : sub_len;

        if (valid_end > valid_begin) {
            std::copy_n(sub_span.data() + valid_begin, valid_end - valid_begin, out.data() + start + valid_begin);
            written = start + valid_end;
        }

        if (end >= n) {
            break;
        }
    }

    return true;
}

struct SegmentHilbertConfig {
    std::size_t min_len = 2U;
    float short_fill = std::numeric_limits<float>::quiet_NaN();
    IFilter * filter = nullptr;
};

[[nodiscard]] bool processSegmentIntoSpan(
        std::span<float const> seg_vals,
        std::span<float> seg_out,
        AnalogHilbertPhaseParams const & params,
        SegmentHilbertConfig const & cfg,
        ComputeContext const & ctx) {
    bool const has_non_finite = std::ranges::any_of(
            seg_vals, [](float const v) noexcept { return !std::isfinite(v); });
    if (!has_non_finite) {
        return transformFiniteRun(seg_vals, seg_out, params, cfg.min_len, cfg.filter, ctx);
    }

    float const nan_val = std::numeric_limits<float>::quiet_NaN();
    std::size_t const seg_n = seg_vals.size();
    std::size_t i = 0U;
    while (i < seg_n) {
        if (!std::isfinite(seg_vals[i])) {
            seg_out[i] = nan_val;
            ++i;
            continue;
        }
        std::size_t const run_start = i;
        while (i < seg_n && std::isfinite(seg_vals[i])) {
            ++i;
        }
        std::size_t const run_len = i - run_start;
        if (run_len < cfg.min_len) {
            std::ranges::fill(seg_out.subspan(run_start, run_len), cfg.short_fill);
            continue;
        }
        if (!transformFiniteRun(
                    seg_vals.subspan(run_start, run_len),
                    seg_out.subspan(run_start, run_len),
                    params,
                    cfg.min_len,
                    cfg.filter,
                    ctx)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::shared_ptr<AnalogTimeSeries> makeEmptyWithTimeFrame(
        AnalogTimeSeries const & input) {
    auto empty = std::make_shared<AnalogTimeSeries>();
    if (auto tf = input.getTimeFrame()) {
        empty->setTimeFrame(std::move(tf));
    }
    return empty;
}

}// namespace

void annotateAnalogHilbertPhaseSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & out_type = requireField(schema, "output_type");
    out_type.display_name = "Output Type";
    out_type.tooltip = "Extract instantaneous phase in [-pi, pi] radians or envelope amplitude";

    auto & max_chunk = requireField(schema, "max_chunk_size");
    max_chunk.display_name = "Max Sub-Chunk Size";
    max_chunk.tooltip =
            "Maximum samples per overlap-discard FFT sub-chunk inside a contiguous segment (0 = whole segment)";
    max_chunk.is_advanced = true;

    auto & overlap = requireField(schema, "overlap_fraction");
    overlap.display_name = "Overlap Fraction";
    overlap.tooltip = "Fractional overlap between adjacent sub-chunks during windowed processing (0.0 to 0.5)";
    overlap.min_value = 0.0;
    overlap.max_value = 0.5;
    overlap.is_advanced = true;

    auto & windowing = requireField(schema, "use_windowing");
    windowing.display_name = "Use Hann Window";
    windowing.tooltip = "Apply a Hann window to each sub-chunk during overlap-discard processing";
    windowing.is_advanced = true;

    auto & apply_bp = requireField(schema, "apply_bandpass_filter");
    apply_bp.display_name = "Apply Bandpass Filter";
    apply_bp.tooltip = "Apply zero-phase Butterworth bandpass filtering before Hilbert extraction";

    auto & low = requireField(schema, "filter_low_freq");
    low.display_name = "Low Cutoff (Hz)";
    low.tooltip = "Bandpass filter low cutoff frequency in Hz";
    low.min_value = 0.0;

    auto & high = requireField(schema, "filter_high_freq");
    high.display_name = "High Cutoff (Hz)";
    high.tooltip = "Bandpass filter high cutoff frequency in Hz";
    high.min_value = 0.0;

    auto & order = requireField(schema, "filter_order");
    order.display_name = "Filter Order";
    order.tooltip = "Butterworth bandpass filter order (1-8)";
    order.min_value = 1.0;
    order.max_value = 8.0;

    auto & fs = requireField(schema, "sampling_rate");
    fs.display_name = "Sampling Rate (Hz)";
    fs.tooltip = "Sampling frequency in Hz used for bandpass filter design";
    fs.min_value = 0.0;

    annotateSegmentGapPolicySchema(schema);
}

std::shared_ptr<AnalogTimeSeries> analogHilbertPhase(
        AnalogTimeSeries const & input,
        AnalogHilbertPhaseParams const & params,
        ComputeContext const & ctx) {
    if (ctx.shouldCancel()) {
        return makeEmptyWithTimeFrame(input);
    }

    auto const data = input.getAnalogTimeSeries();
    std::size_t const n = data.size();
    if (n == 0U) {
        return makeEmptyWithTimeFrame(input);
    }

    bool invalid_filter_config = false;
    auto filter = createValidatedBandpassFilter(params, invalid_filter_config);
    if (invalid_filter_config) {
        return makeEmptyWithTimeFrame(input);
    }

    std::size_t const min_len = minRequiredSegmentLength(params);
    float const short_fill =
            (params.gap_policy.short_chunk_policy == ShortChunkPolicy::FillZero)
                    ? 0.0f
                    : std::numeric_limits<float>::quiet_NaN();

    ctx.reportProgress(5);

    std::size_t processed_samples = 0U;
    std::shared_ptr<AnalogTimeSeries> result;

    SegmentHilbertConfig const seg_cfg{
            .min_len = min_len,
            .short_fill = short_fill,
            .filter = filter.get()};

    if (params.gap_policy.short_chunk_policy != ShortChunkPolicy::DropChunk) {
        result = detail::executeSegmentedAnalogPreservingTimes(
                input,
                params.gap_policy,
                min_len,
                ctx,
                [&](Neuralyzer::Time::ContiguousIndexSegment const & seg,
                    std::span<float> seg_out) -> bool {
                    bool const ok = processSegmentIntoSpan(
                            data.subspan(seg.begin_idx, seg.size()),
                            seg_out,
                            params,
                            seg_cfg,
                            ctx);
                    if (!ok) {
                        return false;
                    }
                    processed_samples += seg.size();
                    ctx.reportProgress(5 + static_cast<int>((90U * processed_samples) / n));
                    return true;
                });
    } else {
        auto const & time_storage = input.getTimeStorage();
        auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(time_storage.get());
        auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(time_storage.get());

        result = detail::executeSegmentedAnalog(
                input,
                params.gap_policy,
                min_len,
                ctx,
                [&](Neuralyzer::Time::ContiguousIndexSegment const & seg,
                    std::vector<float> & out_values,
                    std::vector<TimeFrameIndex> & out_times) -> bool {
                    std::size_t const old_size = out_values.size();
                    out_values.resize(old_size + seg.size());
                    std::span<float> const seg_out(out_values.data() + old_size, seg.size());

                    bool const ok = processSegmentIntoSpan(
                            data.subspan(seg.begin_idx, seg.size()),
                            seg_out,
                            params,
                            seg_cfg,
                            ctx);
                    if (!ok) {
                        return false;
                    }

                    if (dense != nullptr) {
                        std::int64_t const start = dense->getStartIndex().getValue();
                        for (std::size_t idx = seg.begin_idx; idx < seg.end_idx; ++idx) {
                            out_times.emplace_back(start + static_cast<std::int64_t>(idx));
                        }
                    } else if (sparse != nullptr) {
                        auto const & indices = sparse->getTimeIndices();
                        out_times.insert(
                                out_times.end(),
                                indices.begin() + static_cast<std::ptrdiff_t>(seg.begin_idx),
                                indices.begin() + static_cast<std::ptrdiff_t>(seg.end_idx));
                    } else {
                        for (std::size_t idx = seg.begin_idx; idx < seg.end_idx; ++idx) {
                            out_times.push_back(time_storage->getTimeFrameIndexAt(idx));
                        }
                    }

                    processed_samples += seg.size();
                    ctx.reportProgress(5 + static_cast<int>((90U * processed_samples) / n));
                    return true;
                });
    }

    if (!result) {
        return makeEmptyWithTimeFrame(input);
    }

    ctx.reportProgress(100);
    return result;
}

}// namespace Neuralyzer::Transforms::V2::Examples

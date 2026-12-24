/**
 * @file SincInterpolation.cpp
 * @brief Gap-aware polyphase band-limited sinc interpolation implementation.
 */

#include "SincInterpolation.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreMath/sinc_interpolation.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/detail/SegmentedExecution.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

[[nodiscard]] CoreMath::SincWindowType toCoreMathWindow(SincWindowType window) noexcept {
    switch (window) {
        case SincWindowType::Hann:
            return CoreMath::SincWindowType::Hann;
        case SincWindowType::Blackman:
            return CoreMath::SincWindowType::Blackman;
        case SincWindowType::Lanczos:
        default:
            return CoreMath::SincWindowType::Lanczos;
    }
}

[[nodiscard]] CoreMath::BoundaryMode toCoreMathBoundary(BoundaryMode boundary) noexcept {
    switch (boundary) {
        case BoundaryMode::ZeroPad:
            return CoreMath::BoundaryMode::ZeroPad;
        case BoundaryMode::SymmetricExtension:
        default:
            return CoreMath::BoundaryMode::SymmetricExtension;
    }
}

/**
 * @brief Precompute normalized polyphase windowed-sinc kernel rows for fractional phases
 *        `frac in [1, factor - 1]`.
 *
 * Row `(frac - 1)` holds `2 * K` weights corresponding to sample offsets `offset = j - K + 1`
 * relative to `center_n`, matching `CoreMath::SincInterpolator::interpolateAt`.
 */
struct PolyphaseKernelSpec {
    int factor = 1;
    int kernel_half_width = 8;
    CoreMath::SincWindowType window = CoreMath::SincWindowType::Lanczos;
};

[[nodiscard]] std::vector<double> buildPolyphaseKernelTable(PolyphaseKernelSpec const & spec) {
    int const factor = spec.factor;
    int const kernel_half_width = spec.kernel_half_width;
    CoreMath::SincWindowType const window = spec.window;
    auto const tap_count = static_cast<std::size_t>(kernel_half_width) * 2U;
    auto const phase_count = static_cast<std::size_t>(factor - 1);
    std::vector<double> table(phase_count * tap_count);

    double const inv_factor = 1.0 / static_cast<double>(factor);
    for (int frac = 1; frac < factor; ++frac) {
        double const f = static_cast<double>(frac) * inv_factor;
        double * row = table.data() + (static_cast<std::size_t>(frac - 1) * tap_count);
        double weight_sum = 0.0;
        for (std::size_t j = 0U; j < tap_count; ++j) {
            int const offset = static_cast<int>(j) - kernel_half_width + 1;
            double const t = f - static_cast<double>(offset);
            double const w = CoreMath::SincInterpolator::sinc(t) *
                             CoreMath::SincInterpolator::window(t, kernel_half_width, window);
            row[j] = w;
            weight_sum += w;
        }
        if (std::abs(weight_sum) > 1e-12) {
            double const inv_w = 1.0 / weight_sum;
            for (std::size_t j = 0U; j < tap_count; ++j) {
                row[j] *= inv_w;
            }
        }
    }
    return table;
}

[[nodiscard]] inline std::int64_t readTimeIndex(
        TimeIndexStorage const & storage,
        DenseTimeIndexStorage const * dense,
        SparseTimeIndexStorage const * sparse,
        std::size_t idx) noexcept {
    if (dense != nullptr) {
        return dense->getStartIndex().getValue() + static_cast<std::int64_t>(idx);
    }
    if (sparse != nullptr) {
        return sparse->getTimeIndices()[idx].getValue();
    }
    return storage.getTimeFrameIndexAt(idx).getValue();
}

}// anonymous namespace

void annotateSincInterpolationSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & factor = requireField(schema, "upsampling_factor");
    factor.display_name = "Upsampling Factor";
    factor.tooltip = "Integer upsampling factor (>= 1; 1 returns an identity copy)";
    factor.min_value = 1.0;

    auto & half_w = requireField(schema, "kernel_half_width");
    half_w.display_name = "Kernel Half-Width";
    half_w.tooltip = "Half-width of the windowed-sinc kernel in input samples (>= 1)";
    half_w.min_value = 1.0;

    auto & window = requireField(schema, "window_type");
    window.display_name = "Window Type";
    window.tooltip = "Window function applied to taper the sinc kernel (Lanczos, Hann, Blackman)";

    auto & boundary = requireField(schema, "boundary_mode");
    boundary.display_name = "Boundary Mode";
    boundary.tooltip = "Segment-local boundary extension at recording ends and gap walls";

    annotateSegmentGapPolicySchema(schema);
}

std::shared_ptr<AnalogTimeSeries> sincInterpolation(
        AnalogTimeSeries const & input,
        SincInterpolationParams const & params,
        ComputeContext const & ctx) {
    int const factor = params.upsampling_factor;
    int const K = params.kernel_half_width;
    if (factor < 1 || K < 1) {
        return nullptr;
    }

    if (ctx.shouldCancel()) {
        return nullptr;
    }

    auto const data = input.getAnalogTimeSeries();
    std::size_t const n = data.size();
    if (n == 0U) {
        return nullptr;
    }

    auto const & time_storage = input.getTimeStorage();
    if (!time_storage || time_storage->size() != n) {
        return nullptr;
    }

    // Factor == 1: identity copy sharing TimeIndexStorage in O(1)
    if (factor == 1) {
        std::vector<float> output(data.begin(), data.end());
        auto result = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(output))),
                time_storage);
        if (auto tf = input.getTimeFrame()) {
            result->setTimeFrame(std::move(tf));
        }
        ctx.reportProgress(100);
        return result;
    }

    auto const segments = detail::queryContiguousSegments(input, params.gap_policy, ctx);
    if (!segments || segments->empty()) {
        return nullptr;
    }

    bool const drop_isolated =
            (params.gap_policy.short_chunk_policy == ShortChunkPolicy::DropChunk);
    auto const factor_u64 = static_cast<std::size_t>(factor);
    auto const factor_i64 = static_cast<std::int64_t>(factor);
    constexpr std::size_t kMaxSamples =
            static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max());

    // Precompute exact output sample count with overflow guards
    std::size_t total_out = 0U;
    for (auto const & seg: *segments) {
        if (seg.empty()) {
            continue;
        }
        if (seg.size() == 1U) {
            if (drop_isolated) {
                continue;
            }
            if (total_out >= kMaxSamples) {
                return nullptr;
            }
            ++total_out;
            continue;
        }
        std::size_t const intervals = seg.size() - 1U;
        if (intervals > (kMaxSamples - 1U) / factor_u64) {
            return nullptr;
        }
        std::size_t const seg_out = intervals * factor_u64 + 1U;
        if (total_out > kMaxSamples - seg_out) {
            return nullptr;
        }
        total_out += seg_out;
    }

    if (total_out == 0U) {
        return nullptr;
    }

    auto const * dense = dynamic_cast<DenseTimeIndexStorage const *>(time_storage.get());
    auto const * sparse = dynamic_cast<SparseTimeIndexStorage const *>(time_storage.get());
    bool const single_dense =
            (dense != nullptr && segments->size() == 1U &&
             (*segments)[0].begin_idx == 0U && (*segments)[0].end_idx == n);

    auto const window = toCoreMathWindow(params.window_type);
    auto const boundary = toCoreMathBoundary(params.boundary_mode);
    std::vector<double> const kernel_table = buildPolyphaseKernelTable(PolyphaseKernelSpec{
            .factor = factor,
            .kernel_half_width = K,
            .window = window});
    auto const tap_count = static_cast<std::size_t>(K) * 2U;
    auto const k_size = static_cast<std::size_t>(K);

    std::vector<float> output(total_out);
    std::vector<TimeFrameIndex> out_times;
    if (!single_dense) {
        out_times.reserve(total_out);
    }

    std::size_t write_pos = 0U;
    std::size_t const progress_step = std::max<std::size_t>(total_out / 20U, 1024U);
    std::size_t next_progress_at = 0U;

    for (auto const & seg: *segments) {
        if (ctx.shouldCancel()) {
            return nullptr;
        }
        if (seg.empty()) {
            continue;
        }

        std::span<float const> const seg_data = data.subspan(seg.begin_idx, seg.size());
        std::size_t const seg_n = seg_data.size();

        if (seg_n == 1U) {
            if (drop_isolated) {
                continue;
            }
            output[write_pos++] = seg_data[0];
            if (!single_dense) {
                std::int64_t const t0 =
                        readTimeIndex(*time_storage, dense, sparse, seg.begin_idx);
                out_times.emplace_back(t0 * factor_i64);
            }
            continue;
        }

        for (std::size_t s = 0U; s + 1U < seg_n; ++s) {
            if (write_pos >= next_progress_at) {
                if (ctx.shouldCancel()) {
                    return nullptr;
                }
                ctx.reportProgress(static_cast<int>((write_pos * 100U) / total_out));
                next_progress_at = write_pos + progress_step;
            }

            // Exact observed sample passes through verbatim
            output[write_pos++] = seg_data[s];

            std::int64_t t0_scaled = 0;
            std::int64_t dt = 0;
            if (!single_dense) {
                std::int64_t const t0 =
                        readTimeIndex(*time_storage, dense, sparse, seg.begin_idx + s);
                std::int64_t const t1 =
                        readTimeIndex(*time_storage, dense, sparse, seg.begin_idx + s + 1U);
                t0_scaled = t0 * factor_i64;
                dt = t1 - t0;
                out_times.emplace_back(t0_scaled);
            }

            bool const is_interior = (s + 1U >= k_size) && (s + k_size < seg_n);
            if (is_interior) {
                float const * const base = seg_data.data() + (s + 1U - k_size);
                for (int frac = 1; frac < factor; ++frac) {
                    double const * const w_row =
                            kernel_table.data() + (static_cast<std::size_t>(frac - 1) * tap_count);
                    double acc = 0.0;
                    for (std::size_t j = 0U; j < tap_count; ++j) {
                        acc += w_row[j] * static_cast<double>(base[j]);
                    }
                    output[write_pos++] = static_cast<float>(acc);
                    if (!single_dense) {
                        out_times.emplace_back(t0_scaled + dt * frac);
                    }
                }
            } else {
                auto const s_i64 = static_cast<std::int64_t>(s);
                for (int frac = 1; frac < factor; ++frac) {
                    double const * const w_row =
                            kernel_table.data() + (static_cast<std::size_t>(frac - 1) * tap_count);
                    double acc = 0.0;
                    for (std::size_t j = 0U; j < tap_count; ++j) {
                        std::int64_t const src_idx =
                                s_i64 + static_cast<std::int64_t>(j) - static_cast<std::int64_t>(K) + 1;
                        float const sample =
                                CoreMath::SincInterpolator::fetchSample(seg_data, src_idx, boundary);
                        acc += w_row[j] * static_cast<double>(sample);
                    }
                    output[write_pos++] = static_cast<float>(acc);
                    if (!single_dense) {
                        out_times.emplace_back(t0_scaled + dt * frac);
                    }
                }
            }
        }

        // Final exact observed sample of the segment
        output[write_pos++] = seg_data[seg_n - 1U];
        if (!single_dense) {
            std::int64_t const t_last =
                    readTimeIndex(*time_storage, dense, sparse, seg.end_idx - 1U);
            out_times.emplace_back(t_last * factor_i64);
        }
    }

    ctx.reportProgress(100);

    if (single_dense) {
        TimeFrameIndex const start_out{dense->getStartIndex().getValue() * factor_i64};
        auto out_storage = TimeIndexStorageFactory::createDense(start_out, total_out);
        return AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(output))),
                std::move(out_storage));
    }

    return std::make_shared<AnalogTimeSeries>(std::move(output), std::move(out_times));
}

}// namespace Neuralyzer::Transforms::V2::Examples

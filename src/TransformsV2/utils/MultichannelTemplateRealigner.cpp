/**
 * @file MultichannelTemplateRealigner.cpp
 * @brief Implementation of MultichannelTemplateRealigner modular engine.
 */

#include "MultichannelTemplateRealigner.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

MultichannelTemplate MultichannelTemplateRealigner::computeTemplate(
        arma::fmat const & voltage_matrix,
        std::span<int64_t const> event_sample_indices,
        std::span<int const> selected_channels,
        int w_pre,
        int w_post) {

    if (voltage_matrix.is_empty() || selected_channels.empty() ||
        w_pre < 0 || w_post < 0 || w_pre > 65536 || w_post > 65536) {
        return MultichannelTemplate{};
    }

    size_t const num_ch = selected_channels.size();
    size_t const num_pts = static_cast<size_t>(w_pre) + static_cast<size_t>(w_post) + 1U;
    size_t const total_samples = voltage_matrix.n_rows;

    MultichannelTemplate tmpl;
    tmpl.num_channels = num_ch;
    tmpl.num_points = num_pts;
    tmpl.w_pre = w_pre;
    tmpl.w_post = w_post;
    tmpl.data.assign(num_ch * num_pts, 0.0f);

    if (event_sample_indices.empty() || total_samples <= static_cast<size_t>(w_pre) + static_cast<size_t>(w_post)) {
        return tmpl;
    }

    int64_t const min_valid_t = static_cast<int64_t>(w_pre);
    int64_t const max_valid_t = static_cast<int64_t>(total_samples) - 1 - static_cast<int64_t>(w_post);

    size_t valid_event_count = 0;

    for (int64_t const t_event: event_sample_indices) {
        if (t_event < min_valid_t || t_event > max_valid_t) {
            continue;// Skip edge events that cannot fit full template
        }
        ++valid_event_count;

        for (size_t c_idx = 0; c_idx < num_ch; ++c_idx) {
            int const ch = selected_channels[c_idx];
            if (ch < 0 || std::cmp_greater_equal(ch, voltage_matrix.n_cols)) {
                continue;
            }
            float const * col = voltage_matrix.colptr(static_cast<arma::uword>(ch));
            float * tmpl_col = tmpl.data.data() + (c_idx * num_pts);

            for (size_t pt_idx = 0; pt_idx < num_pts; ++pt_idx) {
                int64_t const dt = static_cast<int64_t>(pt_idx) - static_cast<int64_t>(w_pre);
                tmpl_col[pt_idx] += col[t_event + dt];
            }
        }
    }

    if (valid_event_count > 0) {
        float const inv_count = 1.0f / static_cast<float>(valid_event_count);
        for (float & val: tmpl.data) {
            val *= inv_count;
        }
    }

    return tmpl;
}

float MultichannelTemplateRealigner::computeCrossCorrelation(
        arma::fmat const & voltage_matrix,
        int64_t event_sample_index,
        int shift_offset,
        std::span<int const> selected_channels,
        MultichannelTemplate const & tmpl) noexcept {

    int const w_pre = tmpl.w_pre;
    int const w_post = tmpl.w_post;
    size_t const num_ch = selected_channels.size();
    int64_t const total_samples = static_cast<int64_t>(voltage_matrix.n_rows);

    if (tmpl.num_points == 0 || tmpl.num_channels < num_ch || w_pre < 0 || w_post < 0 ||
        total_samples <= static_cast<int64_t>(w_pre) + static_cast<int64_t>(w_post)) {
        return -std::numeric_limits<float>::infinity();
    }

    int64_t const min_event_idx = static_cast<int64_t>(w_pre) - static_cast<int64_t>(shift_offset);
    int64_t const max_event_idx = total_samples - 1 - static_cast<int64_t>(w_post) - static_cast<int64_t>(shift_offset);
    if (event_sample_index < min_event_idx || event_sample_index > max_event_idx) {
        return -std::numeric_limits<float>::infinity();
    }

    int64_t const shifted_center = event_sample_index + static_cast<int64_t>(shift_offset);

    double sum_dot = 0.0;

    size_t const num_pts = static_cast<size_t>(w_pre) + static_cast<size_t>(w_post) + 1U;
    if (tmpl.num_points != num_pts) {
        return -std::numeric_limits<float>::infinity();
    }

    for (size_t c_idx = 0; c_idx < num_ch; ++c_idx) {
        int const ch = selected_channels[c_idx];
        if (ch < 0 || std::cmp_greater_equal(ch, voltage_matrix.n_cols)) {
            continue;
        }
        float const * col = voltage_matrix.colptr(static_cast<arma::uword>(ch));
        float const * tmpl_col = tmpl.channelData(c_idx);

        for (size_t pt_idx = 0; pt_idx < num_pts; ++pt_idx) {
            int64_t const dt = static_cast<int64_t>(pt_idx) - static_cast<int64_t>(w_pre);
            sum_dot += static_cast<double>(col[shifted_center + dt]) * static_cast<double>(tmpl_col[pt_idx]);
        }
    }

    return static_cast<float>(sum_dot);
}

int MultichannelTemplateRealigner::findOptimalDiscreteShift(
        arma::fmat const & voltage_matrix,
        int64_t event_sample_index,
        std::span<int const> selected_channels,
        MultichannelTemplate const & tmpl,
        int search_window) noexcept {

    if (search_window < 0 || search_window > 65536 || tmpl.num_points == 0) {
        return 0;
    }

    int best_shift = 0;
    float max_score = -std::numeric_limits<float>::infinity();

    for (int shift = -search_window; shift <= search_window; ++shift) {
        float const score = computeCrossCorrelation(
                voltage_matrix, event_sample_index, shift, selected_channels, tmpl);
        if (score > max_score) {
            max_score = score;
            best_shift = shift;
        }
    }

    return best_shift;
}

double MultichannelTemplateRealigner::findOptimalSubSampleShift(
        arma::fmat const & voltage_matrix,
        int64_t event_sample_index,
        std::span<int const> selected_channels,
        MultichannelTemplate const & tmpl,
        int search_window,
        int sub_divisions,
        int kernel_half_width) {

    assert(sub_divisions >= 1 && "findOptimalSubSampleShift: sub_divisions must be >= 1");

    int const best_discrete = findOptimalDiscreteShift(
            voltage_matrix, event_sample_index, selected_channels, tmpl, search_window);

    // Fine continuous search within +/- 1.0 sample of best discrete shift
    double const step = 1.0 / static_cast<double>(sub_divisions);
    double const start_shift = static_cast<double>(best_discrete) - 1.0;
    int const total_steps = 2 * sub_divisions;

    int const w_pre = tmpl.w_pre;
    int const w_post = tmpl.w_post;
    size_t const num_ch = selected_channels.size();
    int64_t const total_samples = static_cast<int64_t>(voltage_matrix.n_rows);

    double best_continuous_shift = static_cast<double>(best_discrete);
    double max_score = -std::numeric_limits<double>::infinity();

    for (int step_idx = 0; step_idx <= total_steps; ++step_idx) {
        double const shift = start_shift + static_cast<double>(step_idx) * step;
        double sum_dot = 0.0;
        bool valid = true;

        for (size_t c_idx = 0; c_idx < num_ch; ++c_idx) {
            int const ch = selected_channels[c_idx];
            assert(ch >= 0 && "findOptimalSubSampleShift: channel index must be non-negative");
            float const * col = voltage_matrix.colptr(static_cast<arma::uword>(ch));
            std::span<float const> col_span(col, static_cast<size_t>(total_samples));
            float const * tmpl_col = tmpl.channelData(c_idx);

            for (int dt = -w_pre; dt <= w_post; ++dt) {
                double const sample_pos = static_cast<double>(event_sample_index + dt) + shift;
                if (sample_pos < 0.0 || sample_pos >= static_cast<double>(total_samples - 1)) {
                    valid = false;
                    break;
                }
                float const interp_val = CoreMath::SincInterpolator::interpolateAt(
                        col_span, sample_pos, kernel_half_width, CoreMath::SincWindowType::Hann);
                size_t const pt_idx = static_cast<size_t>(dt + w_pre);
                sum_dot += static_cast<double>(interp_val) * static_cast<double>(tmpl_col[pt_idx]);
            }
            if (!valid) break;
        }

        if (valid && sum_dot > max_score) {
            max_score = sum_dot;
            best_continuous_shift = shift;
        }
    }

    return best_continuous_shift;
}

std::vector<int64_t> MultichannelTemplateRealigner::realignEventsDiscrete(
        arma::fmat const & voltage_matrix,
        std::span<int64_t const> initial_event_sample_indices,
        std::span<int const> selected_channels,
        TemplateRealignerParams const & params) {

    if (initial_event_sample_indices.empty() || selected_channels.empty() ||
        voltage_matrix.is_empty() || params.w_pre < 0 || params.w_post < 0 ||
        params.w_pre > 65536 || params.w_post > 65536 || params.max_iterations <= 0) {
        return {initial_event_sample_indices.begin(), initial_event_sample_indices.end()};
    }

    std::vector<int64_t> current_times(
            initial_event_sample_indices.begin(), initial_event_sample_indices.end());

    int64_t const total_samples = static_cast<int64_t>(voltage_matrix.n_rows);
    if (total_samples <= static_cast<int64_t>(params.w_pre) + static_cast<int64_t>(params.w_post)) {
        return current_times;
    }

    int64_t const min_valid_t = static_cast<int64_t>(params.w_pre);
    int64_t const max_valid_t = total_samples - 1 - static_cast<int64_t>(params.w_post);

    for (int iter = 0; iter < params.max_iterations; ++iter) {
        // 1. Compute current cluster template
        auto const tmpl = computeTemplate(
                voltage_matrix, current_times, selected_channels, params.w_pre, params.w_post);
        if (tmpl.num_points == 0) {
            break;
        }

        // 2. Realign each event to the template
        bool any_shift = false;
        for (int64_t & t_cur: current_times) {
            if (t_cur < min_valid_t || t_cur > max_valid_t) {
                continue;
            }
            int const shift = findOptimalDiscreteShift(
                    voltage_matrix, t_cur, selected_channels, tmpl, params.search_window);
            if (shift != 0) {
                int64_t const new_t = t_cur + static_cast<int64_t>(shift);
                if (new_t >= min_valid_t && new_t <= max_valid_t) {
                    t_cur = new_t;
                    any_shift = true;
                }
            }
        }

        // Convergence check: if no events shifted, stop early
        if (!any_shift) {
            break;
        }
    }

    return current_times;
}

std::vector<double> MultichannelTemplateRealigner::computeSubSampleShifts(
        arma::fmat const & voltage_matrix,
        std::span<int64_t const> event_sample_indices,
        std::span<int const> selected_channels,
        TemplateRealignerParams const & params) {

    if (event_sample_indices.empty() || selected_channels.empty()) {
        return {};
    }

    // 1. Compute converged discrete template
    auto const tmpl = computeTemplate(
            voltage_matrix, event_sample_indices, selected_channels, params.w_pre, params.w_post);

    // 2. Find continuous sub-sample shift for each event
    std::vector<double> shifts(event_sample_indices.size(), 0.0);
    for (size_t i = 0; i < event_sample_indices.size(); ++i) {
        shifts[i] = findOptimalSubSampleShift(
                voltage_matrix,
                event_sample_indices[i],
                selected_channels,
                tmpl,
                params.search_window,
                params.sinc_sub_divisions,
                params.sinc_kernel_half_width);
    }

    return shifts;
}

}// namespace Neuralyzer::Transforms::V2

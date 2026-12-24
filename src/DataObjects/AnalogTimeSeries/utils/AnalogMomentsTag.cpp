/**
 * @file AnalogMomentsTag.cpp
 * @brief Single-pass Welford exact and deterministic-strided approximate moments for `AnalogTimeSeries`.
 */
#include "AnalogMomentsTag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

namespace Neuralyzer {

namespace {

struct WelfordAccumulator {
    std::size_t count{0U};
    double mean{0.0};
    double m2{0.0};
    float min_val{std::numeric_limits<float>::infinity()};
    float max_val{-std::numeric_limits<float>::infinity()};

    void push(float v) noexcept {
        if (!std::isfinite(v)) {
            return;
        }
        ++count;
        double const x = static_cast<double>(v);
        double const delta = x - mean;
        mean += delta / static_cast<double>(count);
        double const delta2 = x - mean;
        m2 += delta * delta2;
        if (v < min_val) {
            min_val = v;
        }
        if (v > max_val) {
            max_val = v;
        }
    }

    [[nodiscard]] AnalogMomentsTag::Result finalize() const noexcept {
        AnalogMomentsTag::Result out;
        out.finite_count = count;
        if (count == 0U) {
            return out;
        }
        out.mean = mean;
        out.min_val = min_val;
        out.max_val = max_val;
        double const var_pop = (m2 > 0.0) ? (m2 / static_cast<double>(count)) : 0.0;
        out.std_dev_population = std::sqrt(var_pop);
        if (count >= 2U) {
            double const var_sample = (m2 > 0.0) ? (m2 / static_cast<double>(count - 1U)) : 0.0;
            out.std_dev_sample = std::sqrt(var_sample);
        }
        return out;
    }
};

}// namespace

AnalogMomentsTag::Result AnalogMomentsTag::compute(
        AnalogTimeSeries const & series,
        Params const & /*params*/) {
    if (series.getNumSamples() == 0U) {
        return {};
    }

    WelfordAccumulator acc;
    std::span<float const> const span = series.getAnalogTimeSeries();
    if (!span.empty()) {
        for (float const v: span) {
            acc.push(v);
        }
        return acc.finalize();
    }

    for (auto const & sample: series.getAllSamples()) {
        acc.push(sample.value());
    }
    return acc.finalize();
}

std::pair<AnalogMomentsTag::Result, bool> AnalogMomentsTag::computeApproximate(
        AnalogTimeSeries const & series,
        Params const & params) {
    std::size_t const n = series.getNumSamples();
    if (n <= kApproximateExactThreshold) {
        return {compute(series, params), true};
    }

    std::span<float const> const span = series.getAnalogTimeSeries();
    if (span.empty()) {
        // Non-contiguous storage (e.g., strided mmap or lazy view): scan exactly
        return {compute(series, params), true};
    }

    std::size_t const stride = std::max<std::size_t>(1U, span.size() / kApproximateTargetSamples);
    if (stride <= 1U) {
        return {compute(series, params), true};
    }

    WelfordAccumulator acc;
    for (std::size_t i = 0U; i < span.size(); i += stride) {
        acc.push(span[i]);
    }
    return {acc.finalize(), false};
}

}// namespace Neuralyzer

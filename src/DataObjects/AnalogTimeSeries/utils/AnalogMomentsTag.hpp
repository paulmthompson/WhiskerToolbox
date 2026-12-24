/**
 * @file AnalogMomentsTag.hpp
 * @brief Compile-time derived-property tag computing exact and deterministic-approximate moments
 *        for `AnalogTimeSeries`
 *
 * Encapsulates single-pass numerically stable Welford summary moments (`mean`, population and
 * sample standard deviations, `min_val`, `max_val`, and `finite_count`) over finite samples of an
 * `AnalogTimeSeries`, together with a deterministic strided approximation for very large series
 * (`> kApproximateExactThreshold` samples). Separating exact (`compute`) and optional approximate
 * (`computeApproximate`) entry points lets callers request fast display estimates or exact
 * statistical moments without coupling Tier-1 `AnalogTimeSeries` to any caching layer.
 *
 * @note Owns pure stateless moment computation over `AnalogTimeSeries`; caching, invalidation,
 *       and fidelity promotion live in upper-tier cache infrastructure.
 */
#ifndef ANALOG_TIME_SERIES_MOMENTS_TAG_HPP
#define ANALOG_TIME_SERIES_MOMENTS_TAG_HPP

#include <cstddef>
#include <limits>
#include <utility>

class AnalogTimeSeries;

namespace Neuralyzer {

/**
 * @brief Derived-property tag for whole-series finite summary moments of an `AnalogTimeSeries`.
 */
struct AnalogMomentsTag {
    struct Params {
        [[nodiscard]] constexpr bool operator==(Params const &) const noexcept = default;
    };

    struct Result {
        double mean{std::numeric_limits<double>::quiet_NaN()};
        double std_dev_population{std::numeric_limits<double>::quiet_NaN()};
        double std_dev_sample{std::numeric_limits<double>::quiet_NaN()};
        float min_val{std::numeric_limits<float>::quiet_NaN()};
        float max_val{std::numeric_limits<float>::quiet_NaN()};
        std::size_t finite_count{0U};
    };

    static constexpr bool depends_on_clock = false;

    /// Series with at most this many samples always execute the exact pass even under approximate queries.
    static constexpr std::size_t kApproximateExactThreshold = 100'000U;

    /// Target sample count for deterministic uniform-stride approximation on larger series.
    static constexpr std::size_t kApproximateTargetSamples = 16'384U;

    /**
     * @brief Compute exact single-pass Welford summary moments over all finite samples in @p series.
     */
    [[nodiscard]] static Result compute(AnalogTimeSeries const & series, Params const & params = {});

    /**
     * @brief Compute moments with an optional deterministic strided approximation on large series.
     *
     * Returns `{result, is_exact}` where `is_exact` is `true` whenever `series.getNumSamples() <=
     * kApproximateExactThreshold` (or the storage is non-contiguous and scanned exactly), and
     * `false` when uniform strided subsampling was used.
     */
    [[nodiscard]] static std::pair<Result, bool> computeApproximate(
            AnalogTimeSeries const & series,
            Params const & params = {});
};

}// namespace Neuralyzer

#endif// ANALOG_TIME_SERIES_MOMENTS_TAG_HPP

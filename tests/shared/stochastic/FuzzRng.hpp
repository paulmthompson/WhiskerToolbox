/**
 * @file FuzzRng.hpp
 * @brief Oracle-agnostic seeded PRNG helpers for stochastic testing and state-machine fuzzing
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_RNG_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_RNG_HPP

#include "Entity/EntityId.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <unordered_set>
#include <utility>

namespace Neuralyzer::TestStochastic {

/// Default maximum TimeFrameIndex used by compact multi-container fuzz workspaces.
inline constexpr std::int64_t kDefaultMaxFrameIndex = 31;

/**
 * @brief Draw a uniform index in `[0, upper_exclusive)`, or `0` when `upper_exclusive <= 1`.
 */
[[nodiscard]] inline std::size_t randomIndex(
        std::mt19937_64 & rng,
        std::size_t upper_exclusive) noexcept {
    if (upper_exclusive <= 1U) {
        return 0U;
    }
    std::uniform_int_distribution<std::size_t> dist(0U, upper_exclusive - 1U);
    return dist(rng);
}

/**
 * @brief Draw a uniform signed 64-bit integer in `[lo_inclusive, hi_inclusive]` (swaps if inverted).
 */
[[nodiscard]] inline std::int64_t randomInt64(
        std::mt19937_64 & rng,
        std::int64_t lo_inclusive,// NOLINT(bugprone-easily-swappable-parameters)
        std::int64_t hi_inclusive) noexcept {
    if (lo_inclusive > hi_inclusive) {
        std::swap(lo_inclusive, hi_inclusive);
    }
    std::uniform_int_distribution<std::int64_t> dist(lo_inclusive, hi_inclusive);
    return dist(rng);
}

/**
 * @brief Safely convert a floating-point fuzz input to a bounded signed 64-bit integer without UB.
 *
 * Clamps in floating-point prior to integer conversion so extreme finite values (`FLT_MAX`,
 * `-2^63`, etc.) and non-finite inputs (`NaN`, `±Inf`) never trigger integer-conversion overflow.
 */
[[nodiscard]] inline std::int64_t clampFiniteToInt64(
        double value,
        std::int64_t lo_inclusive,// NOLINT(bugprone-easily-swappable-parameters)
        std::int64_t hi_inclusive,
        std::int64_t fallback = 0) noexcept {
    if (lo_inclusive > hi_inclusive) {
        std::swap(lo_inclusive, hi_inclusive);
    }
    if (!std::isfinite(value)) {
        return std::clamp(fallback, lo_inclusive, hi_inclusive);
    }
    double const clamped = std::clamp(
            value, static_cast<double>(lo_inclusive), static_cast<double>(hi_inclusive));
    return std::clamp(static_cast<std::int64_t>(clamped), lo_inclusive, hi_inclusive);
}

/**
 * @brief Safely round and clamp a floating-point fuzz input to `[lo_inclusive, hi_inclusive]` without UB.
 */
[[nodiscard]] inline std::int64_t roundFiniteToInt64Clamped(
        double value,
        std::int64_t lo_inclusive,// NOLINT(bugprone-easily-swappable-parameters)
        std::int64_t hi_inclusive,
        std::int64_t fallback = 0) noexcept {
    if (lo_inclusive > hi_inclusive) {
        std::swap(lo_inclusive, hi_inclusive);
    }
    if (!std::isfinite(value)) {
        return std::clamp(fallback, lo_inclusive, hi_inclusive);
    }
    double const clamped = std::clamp(
            value, static_cast<double>(lo_inclusive), static_cast<double>(hi_inclusive));
    return std::clamp(static_cast<std::int64_t>(std::llround(clamped)), lo_inclusive, hi_inclusive);
}

/**
 * @brief Safely map `|value|` modulo @p modulus into `[0, modulus - 1]` without float-to-int UB.
 */
[[nodiscard]] inline std::uint32_t finiteAbsModUint32(
        double value,
        std::uint32_t modulus,
        std::uint32_t fallback = 0U) noexcept {
    if (modulus == 0U || !std::isfinite(value)) {
        return (modulus == 0U) ? 0U : (fallback % modulus);
    }
    double const mag = std::fmod(std::abs(std::trunc(value)), static_cast<double>(modulus));
    if (!std::isfinite(mag) || mag < 0.0) {
        return fallback % modulus;
    }
    auto const out = static_cast<std::uint32_t>(mag);
    return (out < modulus) ? out : (out % modulus);
}

/**
 * @brief Draw a random `TimeFrameIndex` in `[0, max_frame_inclusive]`.
 */
[[nodiscard]] inline TimeFrameIndex randomFrame(
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) noexcept {
    return TimeFrameIndex{randomInt64(rng, 0, max_frame_inclusive)};
}

/**
 * @brief Randomly toggle observer notification (`NotifyObservers::Yes` vs. `No`).
 */
[[nodiscard]] inline NotifyObservers randomNotify(std::mt19937_64 & rng) noexcept {
    return (rng() & 1ULL) != 0ULL ? NotifyObservers::Yes : NotifyObservers::No;
}

/**
 * @brief Draw an ordered `[start, end]` pair of `TimeFrameIndex` values (`start <= end`).
 */
[[nodiscard]] inline std::pair<TimeFrameIndex, TimeFrameIndex> randomOrderedFrameRange(
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex) noexcept {
    std::int64_t a = randomInt64(rng, 0, max_frame_inclusive);
    std::int64_t b = randomInt64(rng, 0, max_frame_inclusive);
    if (a > b) {
        std::swap(a, b);
    }
    return {TimeFrameIndex{a}, TimeFrameIndex{b}};
}

/**
 * @brief Draw a short `[start, end]` interval with bounded width in `[0, max_width]`.
 */
[[nodiscard]] inline TimeFrameInterval randomShortInterval(
        std::mt19937_64 & rng,
        std::int64_t max_frame_inclusive = kDefaultMaxFrameIndex,// NOLINT(bugprone-easily-swappable-parameters)
        std::int64_t max_width = 5) noexcept {
    if (max_frame_inclusive <= 0) {
        return TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{0}};
    }
    std::int64_t const safe_width = std::max<std::int64_t>(0, max_width);
    std::int64_t const s = randomInt64(rng, 0, max_frame_inclusive);
    std::int64_t const max_room = max_frame_inclusive - s;
    std::int64_t const width = randomInt64(rng, 0, std::min(safe_width, max_room));
    return TimeFrameInterval{TimeFrameIndex{s}, TimeFrameIndex{s + width}};
}

/**
 * @brief Sample up to @p max_pick live `EntityId`s (and with 25% probability inject a
 *        phantom/foreign `EntityId` in `[1, max_allocated + 4]` to exercise missing-ID paths).
 */
[[nodiscard]] inline std::unordered_set<EntityId> pickRandomEntityIdSubset(
        std::span<EntityId const> live_ids,
        EntityId max_allocated,
        std::mt19937_64 & rng,
        std::size_t max_pick = 3U) {
    std::unordered_set<EntityId> picked;
    if (!live_ids.empty()) {
        std::size_t const count = randomIndex(rng, std::min(max_pick, live_ids.size()) + 1U);
        for (std::size_t i = 0; i < count; ++i) {
            picked.insert(live_ids[randomIndex(rng, live_ids.size())]);
        }
    }
    if ((rng() & 3ULL) == 0ULL) {
        std::uint64_t const upper =
                (max_allocated.id <= std::numeric_limits<std::uint64_t>::max() - 4ULL)
                        ? (max_allocated.id + 4ULL)
                        : std::numeric_limits<std::uint64_t>::max();
        std::uniform_int_distribution<std::uint64_t> phantom_dist(1ULL, upper);
        picked.insert(EntityId{phantom_dist(rng)});
    }
    return picked;
}

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_RNG_HPP

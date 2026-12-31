/**
 * @file FuzzCampaignEnv.hpp
 * @brief Environment-variable configuration reader for scaling and replaying stochastic test suites
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Resolved runtime campaign overrides read from `WT_FUZZ_*` environment variables.
 *
 * All variables are optional; when unset, test suites run with their deterministic
 * default budgets and base seeds.
 *
 * Supported environment variables:
 * - `WT_FUZZ_SEEDS`          : positive `std::size_t` seed count (e.g. `50000`, `300000`).
 * - `WT_FUZZ_STEPS`          : positive `std::size_t` operations per seed (e.g. `64`, `80`).
 * - `WT_FUZZ_BASE_SEED`      : decimal or `0x`-hex `std::uint64_t`, or `"date"` (UTC `YYYYMMDD` hash).
 * - `WT_FUZZ_SINGLE_SEED`    : decimal or `0x`-hex `std::uint64_t`; forces `num_seeds = 1`,
 *                              `base_seed = value`, and `max_threads = 1` for single-seed replay.
 * - `WT_FUZZ_SWARM_FRACTION` : `double` in `[0.0, 1.0]` controlling the swarm-enabled seed share.
 * - `WT_FUZZ_THREADS`        : `std::size_t` worker thread cap (`0` = hardware concurrency).
 * - `WT_FUZZ_MAX_FAILURES`   : positive `std::size_t` cap on distinct failure keys collected
 *                              before halting (`1` = stop on first failure).
 */
struct FuzzCampaignEnv {
    std::optional<std::size_t> num_seeds;
    std::optional<std::size_t> steps_per_seed;
    std::optional<std::uint64_t> base_seed;
    bool use_utc_date_base_seed = false;
    std::uint64_t resolved_utc_yyyymmdd = 0;
    std::optional<std::uint64_t> single_seed;
    std::optional<double> swarm_fraction;
    std::optional<std::size_t> max_threads;
    std::optional<std::size_t> max_unique_failures;

    /// Read and validate `WT_FUZZ_*` environment variables.
    [[nodiscard]] static FuzzCampaignEnv fromEnvironment();

    /// True when at least one `WT_FUZZ_*` override was parsed from the environment.
    [[nodiscard]] bool hasAnyOverride() const noexcept;

    /// True when seed count, step count, or single-seed replay differs from default smoke budgets
    /// (used to gate hardcoded smoke wall-clock budgets and fixed-seed-count coverage floors).
    [[nodiscard]] bool isExtendedOrSingleSeedRun(
            std::size_t default_num_seeds,// NOLINT(bugprone-easily-swappable-parameters)
            std::size_t default_steps_per_seed) const noexcept;

    /// Resolve the effective base seed for a suite given its default base seed and unique salt.
    [[nodiscard]] std::uint64_t resolveBaseSeed(
            std::uint64_t default_base_seed,// NOLINT(bugprone-easily-swappable-parameters)
            std::uint64_t suite_salt) const noexcept;

    /// Deterministic 64-bit SplitMix64 hash of UTC `YYYYMMDD` mixed with @p suite_salt.
    [[nodiscard]] static std::uint64_t utcDateBaseSeed(std::uint64_t suite_salt) noexcept;

    /// Resolve effective worker thread count (`0` -> auto-capped hardware concurrency, bounded by @p num_seeds).
    [[nodiscard]] static std::size_t resolveWorkerThreads(
            std::size_t requested_threads,// NOLINT(bugprone-easily-swappable-parameters)
            std::size_t num_seeds,
            std::size_t max_default_threads = 8U) noexcept;

    /// Deterministic SplitMix64 mixer.
    [[nodiscard]] static std::uint64_t splitMix64(std::uint64_t value) noexcept;

    /// Log a single-line campaign banner to stdout when any override is active.
    void logResolvedBanner(
            std::string_view suite_name,
            std::size_t resolved_seeds,// NOLINT(bugprone-easily-swappable-parameters)
            std::size_t resolved_steps,
            std::uint64_t resolved_base_seed,
            double resolved_swarm_fraction,
            std::size_t resolved_threads,
            std::size_t resolved_max_failures = 1U) const;
};

/**
 * @brief Mechanically derive a seed-independent failure deduplication key from a violation report.
 *
 * Strips volatile instance tokens (single-quoted keys -> `'<key>'`, double-quoted strings ->
 * `"<str>"`, decimal/hex integers -> `<N>`) while retaining structural coordinates:
 * `<verb> | <phase> | <contract_or_checker> | <normalized_first_violation>`.
 */
[[nodiscard]] std::string normalizeFailureDedupKey(
        std::string_view verb_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string_view phase,
        std::string_view failure_report);

/**
 * @brief Deduplicated failing seed bucket recorded by a multi-seed stateful fuzzer.
 */
struct DeduplicatedSeedFailure {
    std::string dedup_key;
    std::uint64_t first_seed = 0;
    std::size_t failing_step = 0;
    std::size_t duplicate_hits = 1;
    std::string failure_report;
    std::vector<std::string> active_swarm_verbs;
    std::vector<std::string> failing_seed_trace;
};

/**
 * @brief Format all deduplicated failures into a structured multi-block diagnostic report.
 */
[[nodiscard]] std::string formatDeduplicatedFailures(
        std::span<DeduplicatedSeedFailure const> failures,
        std::size_t total_catalog_verbs,
        std::string_view verb_noun);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP

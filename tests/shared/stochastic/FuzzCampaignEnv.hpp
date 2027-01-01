/**
 * @file FuzzCampaignEnv.hpp
 * @brief Environment-variable configuration, deduplicated failure collection, and
 *        parallel work-stealing execution for multi-seed stochastic test suites
 *
 * Centralizes `WT_FUZZ_*` campaign configuration, seed-independent failure-key
 * normalization, thread-safe bounded failure deduplication (`DedupFailureCollector`),
 * and dynamic atomic work-stealing execution (`runParallelFuzzCampaign`). Keeping
 * these mechanics in one shared helper prevents drift in thread clamping, lowest-seed
 * retention, early stopping, and exception capture across stochastic fuzz suites.
 *
 * @note Owns only suite-agnostic campaign plumbing; domain-specific workspace seeding,
 *       command/method dispatch, and invariant verification remain in individual suites.
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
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

/**
 * @brief Thread-safe bounded failure collector that deduplicates failing seeds by
 *        structural failure key and retains the lowest failing seed per bucket.
 */
class DedupFailureCollector {
public:
    explicit DedupFailureCollector(std::size_t max_unique_failures = 1U);

    DedupFailureCollector(DedupFailureCollector const &) = delete;
    DedupFailureCollector & operator=(DedupFailureCollector const &) = delete;
    DedupFailureCollector(DedupFailureCollector &&) = delete;
    DedupFailureCollector & operator=(DedupFailureCollector &&) = delete;
    ~DedupFailureCollector() = default;

    /**
     * @brief Record a failing seed under its normalized structural deduplication key.
     *
     * Computes `normalizeFailureDedupKey(verb, phase, failure_msg)` outside the internal
     * mutex. On duplicate hits, increments `duplicate_hits` and retains the lowest failing
     * seed for deterministic minimization. Once `max_unique_failures` distinct buckets are
     * recorded, `shouldStop()` becomes true.
     */
    void record(
            std::uint64_t seed,// NOLINT(bugprone-easily-swappable-parameters)
            std::size_t step,
            std::string_view verb,// NOLINT(bugprone-easily-swappable-parameters)
            std::string_view phase,
            std::string failure_msg,
            std::vector<std::string> swarm_verbs = {},// NOLINT(bugprone-easily-swappable-parameters)
            std::vector<std::string> trace = {});

    /// Relaxed atomic flag indicating whether the unique-failure cap has been reached.
    [[nodiscard]] bool shouldStop() const noexcept;

    /// Return the current number of distinct failure buckets recorded.
    [[nodiscard]] std::size_t uniqueFailureCount() const;

    /// Return true when no failures have been recorded.
    [[nodiscard]] bool empty() const;

    /// Sort and extract all recorded unique failures in ascending `first_seed` order.
    /// Call after all worker threads have completed.
    [[nodiscard]] std::vector<DeduplicatedSeedFailure> finalize();

private:
    std::size_t _max_unique_failures;
    std::atomic<bool> _stop_requested{false};
    mutable std::mutex _mutex;
    std::map<std::string, std::size_t> _seen_keys;
    std::vector<DeduplicatedSeedFailure> _unique_failures;
};

/**
 * @brief Execution parameters for `runParallelFuzzCampaign()`.
 */
struct ParallelFuzzCampaignConfig {
    std::size_t num_seeds = 0U;
    std::uint64_t start_seed = 0U;
    std::size_t num_workers = 1U;
    std::size_t batch_size = 8U;
    std::string_view suite_name = "FuzzCampaign";
};

/**
 * @brief Execute a multi-seed stochastic campaign using dynamic atomic work stealing.
 *
 * Each worker thread invokes `make_worker_state(worker_idx)` once on that thread (preserving
 * prvalue copy elision for non-movable thread-local RAII guards and scratch pools), then
 * claims contiguous batches of `config.batch_size` seeds until all `config.num_seeds` seeds
 * are dispatched or `collector.shouldStop()` becomes true. Runs inline on the calling thread
 * when the resolved worker count is `1`. Any uncaught exception thrown by a seed or worker
 * initializer is recorded into `collector` rather than terminating the process.
 *
 * @pre When `config.num_workers > 0`, `make_worker_state` is called only with
 *      `worker_idx < min(config.num_workers, config.num_seeds)`.
 */
template<typename WorkerFactoryFn, typename SeedFn>
void runParallelFuzzCampaign(
        ParallelFuzzCampaignConfig const & config,
        DedupFailureCollector & collector,
        WorkerFactoryFn && make_worker_state,
        SeedFn && run_one_seed) {
    if (config.num_seeds == 0U || collector.shouldStop()) {
        return;
    }

    std::size_t const effective_workers =
            FuzzCampaignEnv::resolveWorkerThreads(config.num_workers, config.num_seeds);
    std::size_t const effective_batch = std::max<std::size_t>(1U, config.batch_size);
    std::atomic<std::size_t> next_seed_idx{0U};

    auto run_worker = [&](std::size_t const worker_idx) {
        try {
            auto worker_state = make_worker_state(worker_idx);
            while (!collector.shouldStop()) {
                std::size_t const batch_begin =
                        next_seed_idx.fetch_add(effective_batch, std::memory_order_relaxed);
                if (batch_begin >= config.num_seeds) {
                    break;
                }
                std::size_t const batch_end =
                        std::min(config.num_seeds, batch_begin + effective_batch);
                for (std::size_t s_idx = batch_begin; s_idx < batch_end; ++s_idx) {
                    if (collector.shouldStop()) {
                        return;
                    }
                    std::uint64_t const seed =
                            config.start_seed + static_cast<std::uint64_t>(s_idx);
                    try {
                        run_one_seed(worker_state, seed);
                    } catch (std::exception const & ex) {
                        collector.record(
                                seed,
                                0U,
                                config.suite_name,
                                "exception",
                                std::string{"[UncaughtException] "} + ex.what());
                    } catch (...) {
                        collector.record(
                                seed,
                                0U,
                                config.suite_name,
                                "exception",
                                "[UncaughtException] non-std::exception thrown");
                    }
                }
            }
        } catch (std::exception const & ex) {
            collector.record(
                    config.start_seed,
                    0U,
                    config.suite_name,
                    "worker_init",
                    std::string{"[UncaughtException] "} + ex.what());
        } catch (...) {
            collector.record(
                    config.start_seed,
                    0U,
                    config.suite_name,
                    "worker_init",
                    "[UncaughtException] non-std::exception thrown during worker initialization");
        }
    };

    if (effective_workers <= 1U) {
        run_worker(0U);
        return;
    }

    struct PoolJoinGuard {
        std::vector<std::thread> threads;
        ~PoolJoinGuard() {
            for (std::thread & t: threads) {
                if (t.joinable()) {
                    t.join();
                }
            }
        }
    } pool;

    pool.threads.reserve(effective_workers);
    for (std::size_t w = 0U; w < effective_workers; ++w) {
        pool.threads.emplace_back(run_worker, w);
    }
}

/**
 * @brief Convenience overload of `runParallelFuzzCampaign()` for campaigns without
 *        per-worker scratch state; passes `(worker_idx, seed)` directly to `run_one_seed`.
 */
template<typename SeedFn>
void runParallelFuzzCampaign(
        ParallelFuzzCampaignConfig const & config,
        DedupFailureCollector & collector,
        SeedFn && run_one_seed) {
    runParallelFuzzCampaign(
            config,
            collector,
            [](std::size_t const worker_idx) noexcept { return worker_idx; },
            [&](std::size_t const worker_idx, std::uint64_t const seed) {
                run_one_seed(worker_idx, seed);
            });
}

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_FUZZ_CAMPAIGN_ENV_HPP

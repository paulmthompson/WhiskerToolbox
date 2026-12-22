/**
 * @file SwarmSubsetSampler.hpp
 * @brief Deterministic per-seed Swarm Testing verb-subset selector for stateful fuzzers
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP

#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Configuration for per-seed Swarm Testing verb-subset selection.
 *
 * When a seed falls in the swarm partition (`swarm_seed_fraction`), only a random
 * subset of `[min_subset_size, max_subset_size]` verbs is active for that seed,
 * increasing multi-hop interaction density among selected verbs. Optionally omits
 * destructive verbs so derived chains survive multiple hops without early eviction.
 */
struct SwarmPolicy {
    /// Fraction `[0.0, 1.0]` of seeds using a restricted verb subset (`0.0` = pure uniform).
    double swarm_seed_fraction = 0.50;
    /// Inclusive lower bound on active verbs per swarm seed.
    std::size_t min_subset_size = 5;
    /// Inclusive upper bound on active verbs per swarm seed.
    std::size_t max_subset_size = 8;
    /// Probability `[0.0, 1.0]` within a swarm seed of excluding destructive verbs.
    double suppress_destructive_probability = 0.50;
};

/**
 * @brief Draw the sorted active verb index subset in `[0, total_verbs)` for one seed.
 *
 * Deterministically consumes @p seed_rng so replaying a failing seed reconstructs
 * the exact same active subset with zero external configuration state.
 *
 * @param total_verbs Total number of candidate verbs in the catalog.
 * @param is_destructive_mask Non-zero entries mark container-destroying verbs eligible
 *        for suppression under `policy.suppress_destructive_probability`.
 * @param policy Swarm sampling policy.
 * @param seed_rng Per-seed PRNG stream.
 * @return Sorted indices in `[0, total_verbs)`. Equal to all `[0, total_verbs)` when
 *         the seed runs in full-catalog (uniform) mode.
 */
[[nodiscard]] std::vector<std::size_t> selectSwarmVerbIndices(
        std::size_t total_verbs,
        std::span<std::uint8_t const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng);

/**
 * @brief Convenience overload accepting `std::span<bool const>` destructive masks.
 */
[[nodiscard]] std::vector<std::size_t> selectSwarmVerbIndices(
        std::size_t total_verbs,
        std::span<bool const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng);

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_SWARM_SUBSET_SAMPLER_HPP

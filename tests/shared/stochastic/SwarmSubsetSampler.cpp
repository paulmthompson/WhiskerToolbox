/**
 * @file SwarmSubsetSampler.cpp
 * @brief Implementation of deterministic per-seed Swarm Testing verb-subset sampling
 */
#include "stochastic/SwarmSubsetSampler.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace Neuralyzer::TestStochastic {

namespace {

template<typename MaskElem>
[[nodiscard]] std::vector<std::size_t> selectSwarmVerbIndicesImpl(
        std::size_t total_verbs,
        std::span<MaskElem const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng) {
    std::vector<std::size_t> full_catalog(total_verbs);
    std::ranges::iota(full_catalog, 0U);

    if (total_verbs == 0U) {
        return full_catalog;
    }

    double const swarm_frac = std::clamp(policy.swarm_seed_fraction, 0.0, 1.0);
    if (swarm_frac <= 0.0) {
        return full_catalog;
    }

    std::uniform_real_distribution<double> u01(0.0, 1.0);
    if (u01(seed_rng) >= swarm_frac) {
        return full_catalog;
    }

    double const suppress_prob = std::clamp(policy.suppress_destructive_probability, 0.0, 1.0);
    bool const suppress_destructive = (suppress_prob > 0.0) && (u01(seed_rng) < suppress_prob);

    std::vector<std::size_t> pool;
    pool.reserve(total_verbs);
    for (std::size_t i = 0U; i < total_verbs; ++i) {
        bool const destructive =
                (i < is_destructive_mask.size()) && static_cast<bool>(is_destructive_mask[i]);
        if (suppress_destructive && destructive) {
            continue;
        }
        pool.push_back(i);
    }

    if (pool.empty()) {
        pool = std::move(full_catalog);
    }

    std::size_t const clamped_min = std::clamp<std::size_t>(policy.min_subset_size, 1U, pool.size());
    std::size_t const clamped_max = std::clamp<std::size_t>(
            std::max(policy.min_subset_size, policy.max_subset_size), clamped_min, pool.size());

    std::uniform_int_distribution<std::size_t> size_dist(clamped_min, clamped_max);
    std::size_t const subset_size = size_dist(seed_rng);

    // Partial Fisher-Yates shuffle over pool[0..subset_size)
    for (std::size_t i = 0U; i < subset_size; ++i) {
        std::uniform_int_distribution<std::size_t> swap_dist(i, pool.size() - 1U);
        std::size_t const j = swap_dist(seed_rng);
        std::swap(pool[i], pool[j]);
    }
    pool.resize(subset_size);
    std::ranges::sort(pool);
    return pool;
}

}// namespace

std::vector<std::size_t> selectSwarmVerbIndices(
        std::size_t total_verbs,
        std::span<std::uint8_t const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng) {
    return selectSwarmVerbIndicesImpl(total_verbs, is_destructive_mask, policy, seed_rng);
}

std::vector<std::size_t> selectSwarmVerbIndices(
        std::size_t total_verbs,
        std::span<bool const> is_destructive_mask,
        SwarmPolicy const & policy,
        std::mt19937_64 & seed_rng) {
    return selectSwarmVerbIndicesImpl(total_verbs, is_destructive_mask, policy, seed_rng);
}

}// namespace Neuralyzer::TestStochastic

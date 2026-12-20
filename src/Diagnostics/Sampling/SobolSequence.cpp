/**
 * @file SobolSequence.cpp
 * @brief Implementation of the [0, 1)^D Joe & Kuo Sobol quasi-random sequence generator.
 */
#include "Diagnostics/Sampling/SobolSequence.hpp"

#include <array>
#include <cmath>

namespace Neuralyzer::Diagnostics {

namespace {

constexpr double kTwoPowMinus32 = 1.0 / 4294967296.0;// 2^-32

struct SobolPolySpec {
    std::uint8_t degree;
    std::uint8_t coeff_mask;
    std::array<std::uint8_t, 6> init_m;
};

// Primitive polynomials over GF(2) and odd initial direction numbers m_i < 2^i (Joe & Kuo 2008)
// covering dimensions 1..16 (dimension 0 is the base-2 radical inverse).
constexpr std::array<SobolPolySpec, 16> kSobolPolys = {{
        {.degree = 1, .coeff_mask = 0, .init_m = {1, 0, 0, 0, 0, 0}},
        {.degree = 2, .coeff_mask = 1, .init_m = {1, 3, 0, 0, 0, 0}},
        {.degree = 3, .coeff_mask = 1, .init_m = {1, 3, 1, 0, 0, 0}},
        {.degree = 3, .coeff_mask = 2, .init_m = {1, 1, 5, 0, 0, 0}},
        {.degree = 4, .coeff_mask = 1, .init_m = {1, 1, 3, 3, 0, 0}},
        {.degree = 4, .coeff_mask = 4, .init_m = {1, 3, 5, 13, 0, 0}},
        {.degree = 5, .coeff_mask = 2, .init_m = {1, 1, 5, 5, 17, 0}},
        {.degree = 5, .coeff_mask = 4, .init_m = {1, 3, 1, 7, 5, 0}},
        {.degree = 5, .coeff_mask = 7, .init_m = {1, 1, 7, 11, 19, 0}},
        {.degree = 5, .coeff_mask = 11, .init_m = {1, 3, 3, 9, 7, 0}},
        {.degree = 5, .coeff_mask = 13, .init_m = {1, 3, 7, 5, 29, 0}},
        {.degree = 5, .coeff_mask = 14, .init_m = {1, 1, 3, 13, 25, 0}},
        {.degree = 6, .coeff_mask = 1, .init_m = {1, 1, 3, 7, 21, 9}},
        {.degree = 6, .coeff_mask = 13, .init_m = {1, 1, 7, 13, 7, 35}},
        {.degree = 6, .coeff_mask = 16, .init_m = {1, 3, 5, 11, 27, 49}},
        {.degree = 6, .coeff_mask = 22, .init_m = {1, 3, 1, 15, 19, 53}},
}};

[[nodiscard]] constexpr std::array<std::uint32_t, 32> buildDirectionVectors(std::size_t dim) noexcept {
    std::array<std::uint32_t, 32> v{};
    if (dim == 0U) {
        for (std::uint32_t k = 1U; k <= 32U; ++k) {
            v[k - 1U] = std::uint32_t{1U} << (32U - k);
        }
        return v;
    }

    SobolPolySpec const & spec = kSobolPolys[dim - 1U];
    auto const s = static_cast<std::uint32_t>(spec.degree);
    for (std::uint32_t k = 1U; k <= s; ++k) {
        v[k - 1U] = static_cast<std::uint32_t>(spec.init_m[k - 1U]) << (32U - k);
    }
    for (std::uint32_t k = s + 1U; k <= 32U; ++k) {
        std::uint32_t next_v = v[k - s - 1U] ^ (v[k - s - 1U] >> s);
        for (std::uint32_t j = 1U; j < s; ++j) {
            std::uint32_t const bit =
                    (static_cast<std::uint32_t>(spec.coeff_mask) >> (s - 1U - j)) & 1U;
            if (bit != 0U) {
                next_v ^= v[k - j - 1U];
            }
        }
        v[k - 1U] = next_v;
    }
    return v;
}

constexpr auto buildAllSobolTables() noexcept {
    std::array<std::array<std::uint32_t, 32>, 17> tables{};
    for (std::size_t d = 0U; d < tables.size(); ++d) {
        tables[d] = buildDirectionVectors(d);
    }
    return tables;
}

constexpr auto kSobolDirectionTables = buildAllSobolTables();

[[nodiscard]] constexpr std::uint32_t splitMix32(
        std::uint64_t seed,
        std::size_t dimension) noexcept {
    std::uint64_t z =
            seed + 0x9E3779B97F4A7C15ULL * (static_cast<std::uint64_t>(dimension) + 1ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31U);
    return static_cast<std::uint32_t>(z >> 32U);
}

}// namespace

double sobolCoordinate(
        std::uint32_t sample_index,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t dimension,
        std::uint64_t scramble_seed) noexcept {
    if (dimension < kSobolDirectionTables.size()) {
        auto const & v = kSobolDirectionTables[dimension];
        std::uint32_t acc = 0U;
        std::uint32_t n = sample_index;
        std::size_t bit_idx = 0U;
        while (n != 0U && bit_idx < 32U) {
            if ((n & 1U) != 0U) {
                acc ^= v[bit_idx];
            }
            n >>= 1U;
            ++bit_idx;
        }
        if (scramble_seed != 0ULL) {
            acc ^= splitMix32(scramble_seed, dimension);
        }
        return static_cast<double>(acc) * kTwoPowMinus32;
    }

    double const alpha = std::fmod(
            0.6180339887498948482 * static_cast<double>((dimension * 131U) + 17U),
            1.0);
    double const shift =
            (scramble_seed != 0ULL)
                    ? (static_cast<double>(splitMix32(scramble_seed, dimension)) * kTwoPowMinus32)
                    : 0.0;
    double const raw = std::fmod((static_cast<double>(sample_index) * alpha) + shift, 1.0);
    return (raw < 0.0) ? (raw + 1.0) : raw;
}

void fillSobolPoint(
        std::uint32_t sample_index,
        std::span<double> out_coords,
        std::uint64_t scramble_seed) noexcept {
    for (std::size_t d = 0U; d < out_coords.size(); ++d) {
        out_coords[d] = sobolCoordinate(sample_index, d, scramble_seed);
    }
}

}// namespace Neuralyzer::Diagnostics

/**
 * @file FuzzCampaignEnv.cpp
 * @brief Implementation of FuzzCampaignEnv parsing and UTC date seed derivation
 */
#include "stochastic/FuzzCampaignEnv.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace Neuralyzer::TestStochastic {

namespace {

[[nodiscard]] std::string_view trimWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] bool equalsIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0U; i < lhs.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
            std::tolower(static_cast<unsigned char>(rhs[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::optional<std::uint64_t> parseUint64(std::string_view raw) noexcept {
    std::string_view sv = trimWhitespace(raw);
    if (sv.empty()) {
        return std::nullopt;
    }
    int base = 10;
    if (sv.size() >= 2U && sv[0] == '0' && (sv[1] == 'x' || sv[1] == 'X')) {
        base = 16;
        sv.remove_prefix(2U);
    }
    if (sv.empty()) {
        return std::nullopt;
    }
    std::uint64_t parsed = 0ULL;
    auto const [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed, base);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return parsed;
}

[[nodiscard]] std::optional<double> parseDouble(std::string_view raw) noexcept {
    std::string_view const sv = trimWhitespace(raw);
    if (sv.empty()) {
        return std::nullopt;
    }
    std::string copy(sv);
    char * end_ptr = nullptr;
    double const val = std::strtod(copy.c_str(), &end_ptr);
    if (end_ptr != copy.c_str() + copy.size() || !std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

[[nodiscard]] std::optional<std::string_view> readEnv(char const * name) noexcept {
    char const * val = std::getenv(name);
    if (val == nullptr || val[0] == '\0') {
        return std::nullopt;
    }
    return std::string_view{val};
}

[[nodiscard]] std::uint64_t currentUtcYyyymmdd() noexcept {
    std::time_t const now = std::time(nullptr);
    std::tm utc_tm{};
#if defined(_WIN32)
    gmtime_s(&utc_tm, &now);
#else
    gmtime_r(&now, &utc_tm);
#endif
    auto const year = static_cast<std::uint64_t>(utc_tm.tm_year) + 1900ULL;
    auto const month = static_cast<std::uint64_t>(utc_tm.tm_mon) + 1ULL;
    auto const day = static_cast<std::uint64_t>(utc_tm.tm_mday);
    return (year * 10000ULL) + (month * 100ULL) + day;
}

}// namespace

std::uint64_t FuzzCampaignEnv::splitMix64(std::uint64_t value) noexcept {
    value += 0x9E37'79B9'7F4A'7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58'476D'1CE4'E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D0'49BB'1331'11EBULL;
    return value ^ (value >> 31U);
}

std::uint64_t FuzzCampaignEnv::utcDateBaseSeed(std::uint64_t suite_salt) noexcept {
    std::uint64_t const yyyymmdd = currentUtcYyyymmdd();
    return splitMix64(yyyymmdd ^ splitMix64(suite_salt));
}

FuzzCampaignEnv FuzzCampaignEnv::fromEnvironment() {
    FuzzCampaignEnv env;

    if (auto const raw = readEnv("WT_FUZZ_SEEDS")) {
        if (auto const parsed = parseUint64(*raw); parsed && *parsed > 0ULL) {
            env.num_seeds = static_cast<std::size_t>(*parsed);
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_STEPS")) {
        if (auto const parsed = parseUint64(*raw); parsed && *parsed > 0ULL) {
            env.steps_per_seed = static_cast<std::size_t>(*parsed);
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_BASE_SEED")) {
        std::string_view const trimmed = trimWhitespace(*raw);
        if (equalsIgnoreCase(trimmed, "date")) {
            env.use_utc_date_base_seed = true;
            env.base_seed = utcDateBaseSeed(0ULL);
        } else if (auto const parsed = parseUint64(trimmed)) {
            env.base_seed = parsed;
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_SWARM_FRACTION")) {
        if (auto const parsed = parseDouble(*raw)) {
            env.swarm_fraction = std::clamp(*parsed, 0.0, 1.0);
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_THREADS")) {
        if (auto const parsed = parseUint64(*raw)) {
            env.max_threads = static_cast<std::size_t>(*parsed);
        }
    }

    // WT_FUZZ_SINGLE_SEED takes precedence over seed count, base seed, and thread count
    if (auto const raw = readEnv("WT_FUZZ_SINGLE_SEED")) {
        if (auto const parsed = parseUint64(*raw)) {
            env.single_seed = parsed;
            env.num_seeds = 1U;
            env.base_seed = parsed;
            env.use_utc_date_base_seed = false;
            env.max_threads = 1U;
        }
    }

    return env;
}

bool FuzzCampaignEnv::hasAnyOverride() const noexcept {
    return num_seeds.has_value() ||
           steps_per_seed.has_value() ||
           base_seed.has_value() ||
           use_utc_date_base_seed ||
           single_seed.has_value() ||
           swarm_fraction.has_value() ||
           max_threads.has_value();
}

bool FuzzCampaignEnv::isExtendedOrSingleSeedRun(
        std::size_t default_num_seeds,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t default_steps_per_seed) const noexcept {
    if (single_seed.has_value()) {
        return true;
    }
    if (num_seeds.has_value() && *num_seeds != default_num_seeds) {
        return true;
    }
    if (steps_per_seed.has_value() && *steps_per_seed != default_steps_per_seed) {
        return true;
    }
    return false;
}

std::uint64_t FuzzCampaignEnv::resolveBaseSeed(
        std::uint64_t default_base_seed,// NOLINT(bugprone-easily-swappable-parameters)
        std::uint64_t suite_salt) const noexcept {
    if (single_seed.has_value()) {
        return *single_seed;
    }
    if (use_utc_date_base_seed) {
        return utcDateBaseSeed(suite_salt);
    }
    if (base_seed.has_value()) {
        return *base_seed;
    }
    return default_base_seed;
}

void FuzzCampaignEnv::logResolvedBanner(
        std::string_view suite_name,
        std::size_t resolved_seeds,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t resolved_steps,
        std::uint64_t resolved_base_seed,
        double resolved_swarm_fraction,
        std::size_t resolved_threads) const {
    if (!hasAnyOverride()) {
        return;
    }
    std::ostringstream oss;
    oss << "[WT_FUZZ] suite=" << suite_name
        << " seeds=" << resolved_seeds
        << " steps=" << resolved_steps
        << " base_seed=0x" << std::hex << resolved_base_seed << std::dec
        << " (" << resolved_base_seed << ")"
        << " swarm_fraction=" << std::fixed << std::setprecision(2) << resolved_swarm_fraction
        << " threads=" << resolved_threads;
    if (single_seed.has_value()) {
        oss << " mode=single_seed_replay";
    } else if (use_utc_date_base_seed) {
        oss << " seed_source=utc_date(" << currentUtcYyyymmdd() << ")";
    }
    std::cout << oss.str() << '\n';
}

}// namespace Neuralyzer::TestStochastic

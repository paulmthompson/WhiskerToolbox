/**
 * @file FuzzCampaignEnv.cpp
 * @brief Implementation of FuzzCampaignEnv, DedupFailureCollector, and failure formatting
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
#include <thread>
#include <utility>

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
    auto const year = static_cast<std::uint64_t>(utc_tm.tm_year) + std::uint64_t{1900};
    auto const month = static_cast<std::uint64_t>(utc_tm.tm_mon) + std::uint64_t{1};
    auto const day = static_cast<std::uint64_t>(utc_tm.tm_mday);
    return (year * std::uint64_t{10000}) + (month * std::uint64_t{100}) + day;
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

std::size_t FuzzCampaignEnv::resolveWorkerThreads(
        std::size_t requested_threads,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t num_seeds,
        std::size_t max_default_threads) noexcept {
    std::size_t workers = requested_threads;
    if (workers == 0U) {
        std::size_t const hw = std::max<std::size_t>(1U, std::thread::hardware_concurrency());
        workers = std::min(hw, std::max<std::size_t>(1U, max_default_threads));
    }
    return std::max<std::size_t>(1U, std::min(workers, std::max<std::size_t>(1U, num_seeds)));
}

FuzzCampaignEnv FuzzCampaignEnv::fromEnvironment() {
    FuzzCampaignEnv env;

    auto warn_invalid = [](char const * var_name, std::string_view raw, char const * expected) {
        std::cerr << "[WT_FUZZ] WARNING: ignoring invalid " << var_name << "='" << raw
                  << "' (expected " << expected << ")\n";
    };

    if (auto const raw = readEnv("WT_FUZZ_SEEDS")) {
        if (auto const parsed = parseUint64(*raw); parsed && *parsed > 0ULL) {
            env.num_seeds = static_cast<std::size_t>(*parsed);
        } else {
            warn_invalid("WT_FUZZ_SEEDS", *raw, "positive integer");
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_STEPS")) {
        if (auto const parsed = parseUint64(*raw); parsed && *parsed > 0ULL) {
            env.steps_per_seed = static_cast<std::size_t>(*parsed);
        } else {
            warn_invalid("WT_FUZZ_STEPS", *raw, "positive integer");
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_BASE_SEED")) {
        std::string_view const trimmed = trimWhitespace(*raw);
        if (equalsIgnoreCase(trimmed, "date")) {
            env.use_utc_date_base_seed = true;
            env.resolved_utc_yyyymmdd = currentUtcYyyymmdd();
            env.base_seed = splitMix64(env.resolved_utc_yyyymmdd ^ splitMix64(0ULL));
        } else if (auto const parsed = parseUint64(trimmed)) {
            env.base_seed = parsed;
        } else {
            warn_invalid("WT_FUZZ_BASE_SEED", *raw, "'date' or decimal/0x-hex uint64");
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_SWARM_FRACTION")) {
        if (auto const parsed = parseDouble(*raw)) {
            env.swarm_fraction = std::clamp(*parsed, 0.0, 1.0);
        } else {
            warn_invalid("WT_FUZZ_SWARM_FRACTION", *raw, "finite float in [0.0, 1.0]");
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_THREADS")) {
        if (auto const parsed = parseUint64(*raw)) {
            env.max_threads = static_cast<std::size_t>(*parsed);
        } else {
            warn_invalid("WT_FUZZ_THREADS", *raw, "non-negative integer");
        }
    }

    if (auto const raw = readEnv("WT_FUZZ_MAX_FAILURES")) {
        if (auto const parsed = parseUint64(*raw); parsed && *parsed > 0ULL) {
            env.max_unique_failures = static_cast<std::size_t>(*parsed);
        } else {
            warn_invalid("WT_FUZZ_MAX_FAILURES", *raw, "positive integer");
        }
    }

    // WT_FUZZ_SINGLE_SEED takes precedence over seed count, base seed, thread count, and failure cap
    if (auto const raw = readEnv("WT_FUZZ_SINGLE_SEED")) {
        if (auto const parsed = parseUint64(*raw)) {
            env.single_seed = parsed;
            env.num_seeds = 1U;
            env.base_seed = parsed;
            env.use_utc_date_base_seed = false;
            env.max_threads = 1U;
            env.max_unique_failures = 1U;
        } else {
            warn_invalid("WT_FUZZ_SINGLE_SEED", *raw, "decimal/0x-hex uint64");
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
           max_threads.has_value() ||
           max_unique_failures.has_value();
}

bool FuzzCampaignEnv::isExtendedOrSingleSeedRun(
        std::size_t default_num_seeds,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t default_steps_per_seed) const noexcept {
    if (single_seed.has_value() ||
        max_threads.has_value() ||
        base_seed.has_value() ||
        use_utc_date_base_seed ||
        swarm_fraction.has_value()) {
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
        std::uint64_t const yyyymmdd =
                (resolved_utc_yyyymmdd != 0ULL) ? resolved_utc_yyyymmdd : currentUtcYyyymmdd();
        return splitMix64(yyyymmdd ^ splitMix64(suite_salt));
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
        double resolved_swarm_fraction,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t resolved_threads,  // NOLINT(bugprone-easily-swappable-parameters)
        std::size_t resolved_max_failures) const {
    if (!hasAnyOverride()) {
        return;
    }
    std::size_t const effective_threads =
            (resolved_threads == 0U) ? resolveWorkerThreads(0U, resolved_seeds) : resolved_threads;
    std::ostringstream oss;
    oss << "[WT_FUZZ] suite=" << suite_name
        << " seeds=" << resolved_seeds
        << " steps=" << resolved_steps
        << " base_seed=0x" << std::hex << resolved_base_seed << std::dec
        << " (" << resolved_base_seed << ")"
        << " swarm_fraction=" << std::fixed << std::setprecision(4) << resolved_swarm_fraction
        << " threads=" << effective_threads
        << " max_failures=" << resolved_max_failures;
    if (single_seed.has_value()) {
        oss << " mode=single_seed_replay";
    } else if (use_utc_date_base_seed) {
        std::uint64_t const yyyymmdd =
                (resolved_utc_yyyymmdd != 0ULL) ? resolved_utc_yyyymmdd : currentUtcYyyymmdd();
        oss << " seed_source=utc_date(" << yyyymmdd << ")";
    }
    std::cout << oss.str() << '\n';
}

namespace {

[[nodiscard]] bool isValidContractOrCheckerTag(std::string_view tag) noexcept {
    if (tag.empty() || std::isalpha(static_cast<unsigned char>(tag.front())) == 0) {
        return false;
    }
    return std::ranges::none_of(tag, [](char ch) noexcept {
        return ch == '"' || ch == '{' || ch == '}' || ch == ',' || ch == ':';
    });
}

[[nodiscard]] std::string extractContractOrCheckerTag(std::string_view text) {
    std::string best_tag;
    std::size_t pos = 0U;
    while (pos < text.size()) {
        std::size_t const open = text.find('[', pos);
        if (open == std::string_view::npos) {
            break;
        }
        std::size_t const close = text.find(']', open + 1U);
        if (close == std::string_view::npos) {
            break;
        }
        std::string_view const tag = text.substr(open + 1U, close - open - 1U);
        pos = close + 1U;
        if (!isValidContractOrCheckerTag(tag)) {
            continue;
        }
        if (tag.starts_with("CommandContractGuard")) {
            if (best_tag.empty()) {
                best_tag.assign(tag);
            }
            // Skip past `Cmd(<params_json>): ` so embedded JSON arrays (e.g. "entity_ids":[12, 47])
            // are never mistaken for contract/checker tags.
            std::size_t const nl = text.find('\n', pos);
            std::size_t const sep = text.find("): ", pos);
            if (sep != std::string_view::npos && (nl == std::string_view::npos || sep < nl)) {
                pos = sep + 3U;
            }
            continue;
        }
        best_tag.assign(tag);
        break;
    }
    return best_tag.empty() ? std::string{"Invariant"} : best_tag;
}

[[nodiscard]] std::string_view extractPrimaryViolationLine(std::string_view report) noexcept {
    std::string_view first_non_empty;
    std::size_t pos = 0U;
    while (pos < report.size()) {
        std::size_t const nl = report.find('\n', pos);
        std::string_view const raw_line =
                (nl == std::string_view::npos) ? report.substr(pos) : report.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? report.size() : (nl + 1U);

        std::string_view line = trimWhitespace(raw_line);
        if (line.empty()) {
            continue;
        }
        if (first_non_empty.empty()) {
            first_non_empty = line;
        }
        if (line.starts_with("SnapshotDiff:") ||
            line.find("recorded ") != std::string_view::npos ||
            line.find("FAILED with ") != std::string_view::npos ||
            line.find(" FAIL (") != std::string_view::npos ||
            line.find(" FAILED (") != std::string_view::npos) {
            continue;
        }
        // Strip leading "- " bullet or "1. " list numbering when present
        if (line.starts_with("- ")) {
            line = trimWhitespace(line.substr(2U));
        } else if (line.size() >= 3U && std::isdigit(static_cast<unsigned char>(line[0])) != 0) {
            std::size_t idx = 0U;
            while (idx < line.size() && std::isdigit(static_cast<unsigned char>(line[idx])) != 0) {
                ++idx;
            }
            if (idx + 1U < line.size() && line[idx] == '.' && line[idx + 1U] == ' ') {
                line = trimWhitespace(line.substr(idx + 2U));
            }
        }
        if (!line.empty()) {
            return line;
        }
    }
    return first_non_empty;
}

[[nodiscard]] std::string normalizeVolatileTokens(std::string_view line) {
    std::string out;
    out.reserve(line.size());
    std::size_t i = 0U;
    while (i < line.size()) {
        char const c = line[i];
        bool const prev_is_alnum =
                (i > 0U && std::isalnum(static_cast<unsigned char>(line[i - 1U])) != 0);
        if (c == '\'' && !prev_is_alnum) {
            std::size_t const end = line.find('\'', i + 1U);
            if (end != std::string_view::npos) {
                out.append("'<key>'");
                i = end + 1U;
                continue;
            }
        } else if (c == '"') {
            std::size_t const end = line.find('"', i + 1U);
            if (end != std::string_view::npos) {
                out.append("\"<str>\"");
                i = end + 1U;
                continue;
            }
        } else if (c == '0' && i + 2U < line.size() && (line[i + 1U] == 'x' || line[i + 1U] == 'X') &&
                   std::isxdigit(static_cast<unsigned char>(line[i + 2U])) != 0) {
            i += 2U;
            while (i < line.size() && std::isxdigit(static_cast<unsigned char>(line[i])) != 0) {
                ++i;
            }
            out.append("<N>");
            continue;
        } else if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
                   ((c == '-' || c == '+') && !prev_is_alnum && i + 1U < line.size() &&
                    std::isdigit(static_cast<unsigned char>(line[i + 1U])) != 0)) {
            if (c == '-' || c == '+') {
                ++i;
            }
            while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i])) != 0) {
                ++i;
            }
            if (i + 1U < line.size() && line[i] == '.' &&
                std::isdigit(static_cast<unsigned char>(line[i + 1U])) != 0) {
                ++i;
                while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i])) != 0) {
                    ++i;
                }
            }
            if (i < line.size() && (line[i] == 'e' || line[i] == 'E')) {
                std::size_t exp_i = i + 1U;
                if (exp_i < line.size() && (line[exp_i] == '+' || line[exp_i] == '-')) {
                    ++exp_i;
                }
                if (exp_i < line.size() &&
                    std::isdigit(static_cast<unsigned char>(line[exp_i])) != 0) {
                    i = exp_i;
                    while (i < line.size() &&
                           std::isdigit(static_cast<unsigned char>(line[i])) != 0) {
                        ++i;
                    }
                }
            }
            out.append("<N>");
            continue;
        } else if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            if (!out.empty() && out.back() != ' ') {
                out.push_back(' ');
            }
            ++i;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    constexpr std::size_t kMaxNormalizedLen = 160U;
    if (out.size() > kMaxNormalizedLen) {
        out.resize(kMaxNormalizedLen);
    }
    return out;
}

}// namespace

std::string normalizeFailureDedupKey(
        std::string_view verb_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string_view phase,    // NOLINT(bugprone-easily-swappable-parameters)
        std::string_view failure_report) {
    std::string const tag = extractContractOrCheckerTag(failure_report);
    std::string_view const leaf = extractPrimaryViolationLine(failure_report);
    std::string const norm_leaf = normalizeVolatileTokens(leaf);

    std::string key;
    key.reserve(verb_name.size() + phase.size() + tag.size() + norm_leaf.size() + 12U);
    key.append(verb_name.empty() ? std::string_view{"<unknown>"} : verb_name);
    key.append(" | ");
    key.append(phase.empty() ? std::string_view{"exec"} : phase);
    key.append(" | ");
    key.append(tag);
    key.append(" | ");
    key.append(norm_leaf);
    return key;
}

std::string formatDeduplicatedFailures(
        std::span<DeduplicatedSeedFailure const> failures,
        std::size_t total_catalog_verbs,
        std::string_view verb_noun) {
    std::ostringstream oss;
    for (std::size_t idx = 0U; idx < failures.size(); ++idx) {
        DeduplicatedSeedFailure const & f = failures[idx];
        oss << "=== Unique Failure " << (idx + 1U) << "/" << failures.size()
            << " (hits=" << f.duplicate_hits << ") ===\n";
        oss << "DedupKey: " << f.dedup_key << "\n";
        oss << "Failing seed=" << f.first_seed << " step=" << f.failing_step << "\n";
        if (!f.active_swarm_verbs.empty()) {
            oss << "Active swarm (" << f.active_swarm_verbs.size();
            if (total_catalog_verbs > 0U) {
                oss << "/" << total_catalog_verbs;
            }
            oss << " " << verb_noun << "): [";
            for (std::size_t i = 0U; i < f.active_swarm_verbs.size(); ++i) {
                if (i > 0U) {
                    oss << ", ";
                }
                oss << f.active_swarm_verbs[i];
            }
            oss << "]\n";
        }
        oss << f.failure_report << "\nTrace (" << f.failing_seed_trace.size() << " step(s)):\n";
        for (std::size_t step_i = 0U; step_i < f.failing_seed_trace.size(); ++step_i) {
            oss << "  [" << step_i << "] " << f.failing_seed_trace[step_i] << "\n";
        }
    }
    return oss.str();
}

DedupFailureCollector::DedupFailureCollector(std::size_t const max_unique_failures)
    : _max_unique_failures(std::max<std::size_t>(1U, max_unique_failures)) {}

void DedupFailureCollector::record(
        std::uint64_t const seed,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t const step,
        std::string_view const verb,// NOLINT(bugprone-easily-swappable-parameters)
        std::string_view const phase,
        std::string failure_msg,
        std::vector<std::string> swarm_verbs,// NOLINT(bugprone-easily-swappable-parameters)
        std::vector<std::string> trace) {
    std::string const key = normalizeFailureDedupKey(verb, phase, failure_msg);
    std::scoped_lock const lock(_mutex);
    if (auto const it = _seen_keys.find(key); it != _seen_keys.end()) {
        auto & rec = _unique_failures[it->second];
        ++rec.duplicate_hits;
        if (seed < rec.first_seed) {
            rec.first_seed = seed;
            rec.failing_step = step;
            rec.failure_report = std::move(failure_msg);
            rec.active_swarm_verbs = std::move(swarm_verbs);
            rec.failing_seed_trace = std::move(trace);
        }
        return;
    }
    if (_unique_failures.size() < _max_unique_failures) {
        _seen_keys.emplace(key, _unique_failures.size());
        _unique_failures.push_back(DeduplicatedSeedFailure{
                .dedup_key = key,
                .first_seed = seed,
                .failing_step = step,
                .duplicate_hits = 1U,
                .failure_report = std::move(failure_msg),
                .active_swarm_verbs = std::move(swarm_verbs),
                .failing_seed_trace = std::move(trace)});
    }
    if (_unique_failures.size() >= _max_unique_failures) {
        _stop_requested.store(true, std::memory_order_relaxed);
    }
}

bool DedupFailureCollector::shouldStop() const noexcept {
    return _stop_requested.load(std::memory_order_relaxed);
}

std::size_t DedupFailureCollector::uniqueFailureCount() const {
    std::scoped_lock const lock(_mutex);
    return _unique_failures.size();
}

bool DedupFailureCollector::empty() const {
    std::scoped_lock const lock(_mutex);
    return _unique_failures.empty();
}

std::vector<DeduplicatedSeedFailure> DedupFailureCollector::finalize() {
    std::scoped_lock const lock(_mutex);
    std::ranges::sort(
            _unique_failures,
            [](DeduplicatedSeedFailure const & a, DeduplicatedSeedFailure const & b) {
                return a.first_seed < b.first_seed;
            });
    _seen_keys.clear();
    auto out = std::move(_unique_failures);
    _unique_failures.clear();
    return out;
}

}// namespace Neuralyzer::TestStochastic

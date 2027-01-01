/**
 * @file TensorDesignFuzzCoverage.test.cpp
 * @brief `ShadowOracle` v2 coverage suite for `BuildTensorDesign`: failure atomicity, sub-payload
 *        validation, derived/linear/stub clocks, exhaustive row-source x preset sweep, and
 *        multi-threaded `WT_FUZZ_*`-scaled contract & counterfactual cell-lineage fuzzing.
 */

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/Core/Validation.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/EntityInvariantChecker.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "oracle_v2/CommandContractGuard.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"
#include "oracle_v2/MetamorphicLineageVerifier.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/SwarmSubsetSampler.hpp"
#include "stochastic/TensorDesignFuzzFixtures.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::OracleV2::CommandContractGuard;
using Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries;
using Neuralyzer::Entity::OracleV2::synthesizeBuildTensorDesignCommandJson;
using Neuralyzer::Entity::OracleV2::verifyTensorDesignMetamorphicLineage;
using Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson;
using Neuralyzer::TensorDesign::serializeDesignSpecJson;
using Neuralyzer::TestStochastic::collectTensorDesignJsonSeeds;
using Neuralyzer::TestStochastic::DeduplicatedSeedFailure;
using Neuralyzer::TestStochastic::formatDeduplicatedFailures;
using Neuralyzer::TestStochastic::FuzzCampaignEnv;
using Neuralyzer::TestStochastic::FuzzTensorDesignWorkspaceSpec;
using Neuralyzer::TestStochastic::normalizeFailureDedupKey;
using Neuralyzer::TestStochastic::populateFuzzTensorDesignWorkspace;
using Neuralyzer::TestStochastic::ScratchArtifactPool;
using Neuralyzer::TestStochastic::selectSwarmVerbIndices;
using Neuralyzer::TestStochastic::SwarmPolicy;
using Neuralyzer::TestStochastic::verifyDesignedTensorInvariants;

[[nodiscard]] constexpr std::size_t resolveDesignsPerSeed(std::size_t const raw_steps) noexcept {
    if (raw_steps <= 12U) {
        return std::max<std::size_t>(1U, raw_steps);
    }
    return std::clamp<std::size_t>(raw_steps / 16U, 2U, 6U);
}

[[nodiscard]] commands::SequenceResult dispatchBuildCommand(
        std::string const & cmd_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & raw_json,
        commands::CommandContext const & ctx) {
    commands::CommandDescriptor desc;
    desc.command_name = cmd_name;
    auto parsed = rfl::json::read<rfl::Generic>(raw_json);
    REQUIRE(parsed);
    desc.parameters = std::move(parsed.value());

    commands::CommandSequenceDescriptor seq;
    seq.commands.push_back(std::move(desc));
    return commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
}

}// namespace

TEST_CASE("ShadowOracle TensorDesign - BuildTensorDesign failure atomicity, sub-payload validator, derived clocks, and Mode 3 overwrite",
          "[Entity][ShadowOracle][TensorDesign]") {
    registerAllEnrolledCommandLibraries();

    ScratchArtifactPool scratch("td_oracle_unit", /*seed_baseline=*/false);
    auto dm = std::make_shared<DataManager>();
    {
        commands::CommandGuard const guard;
        populateFuzzTensorDesignWorkspace(
                *dm,
                FuzzTensorDesignWorkspaceSpec{
                        .rng_seed = 0x4B01ULL,
                        .extra_clock_mode = 2U,
                        .upstream_hop_mode = 1U});
    }

    // 1. Sub-payload static validator catches malformed / empty / mismatched DesignSpecs
    auto const * validator = commands::findCommandSubPayloadValidator("BuildTensorDesign");
    REQUIRE(validator != nullptr);
    CHECK_FALSE(
            (*validator)(commands::SubPayloadSourceKind::InlineJson, "{}", std::nullopt).valid);

    CommandContractGuard contract_guard;
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = &contract_guard;

    // 2. Derived, linear, and 0-frame stub clocks created via IO TimeFrame commands
    auto const ev_keys = dm->getKeys<DigitalEventSeries>();
    auto const ana_keys = dm->getKeys<AnalogTimeSeries>();
    REQUIRE_FALSE(ev_keys.empty());
    REQUIRE_FALSE(ana_keys.empty());

    REQUIRE(dispatchBuildCommand(
                    "DeclareTimeFrame", R"({"time_key":"stub_zero_clk"})", ctx)
                    .result.success);
    REQUIRE(dispatchBuildCommand(
                    "CreateLinearTimeFrame",
                    R"({"output_time_key":"lin_clk","count":24,"start_tick":0,"step_ticks":15,"overwrite":true})",
                    ctx)
                    .result.success);
    REQUIRE(dispatchBuildCommand(
                    "CreateDerivedTimeFrame",
                    nlohmann::json{
                            {"output_time_key", "derived_ev_clk"},
                            {"source_time_key", dm->getTimeKey(ev_keys.front()).str()},
                            {"source_series_key", ev_keys.front()},
                            {"source_type", "event"},
                            {"overwrite", true}}
                            .dump(),
                    ctx)
                    .result.success);
    REQUIRE(contract_guard.ok());

    // 3. Failure-atomicity gates (0 sources, 2 sources, missing file, 0-frame stub clock)
    CHECK_FALSE(
            dispatchBuildCommand("BuildTensorDesign", R"({"output_key":"never_0"})", ctx)
                    .result.success);
    CHECK_FALSE(
            dispatchBuildCommand(
                    "BuildTensorDesign",
                    R"({"output_key":"never_1","design_json_path":"/no/such.json","inline_design_json":"{}"})",
                    ctx)
                    .result.success);
    nlohmann::json const stub_spec = {
            {"tensor_key", "never_stub"},
            {"row_source", {{"kind", "TimeFrame"}, {"time_key", "stub_zero_clk"}}},
            {"columns", {{{"name", "c0"}, {"source_key", ana_keys.front()}}}}};
    CHECK_FALSE(
            dispatchBuildCommand(
                    "BuildTensorDesign",
                    nlohmann::json{
                            {"output_key", "never_stub"},
                            {"inline_design_json", stub_spec.dump()}}
                            .dump(),
                    ctx)
                    .result.success);
    REQUIRE(contract_guard.ok());
    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());

    // 4. Positive derived-clock TimeFrame tensor via embedded tensor_key (output_key == "")
    nlohmann::json const lin_spec = {
            {"tensor_key", "lin_clk_tensor"},
            {"row_source", {{"kind", "TimeFrame"}, {"time_key", "lin_clk"}}},
            {"columns", {{{"name", "ana_col"}, {"source_key", ana_keys.front()}}}}};
    CHECK((*validator)(commands::SubPayloadSourceKind::InlineJson, lin_spec.dump(), std::nullopt)
                  .valid);

    REQUIRE(dispatchBuildCommand(
                    "BuildTensorDesign",
                    nlohmann::json{
                            {"output_key", ""},
                            {"inline_design", lin_spec},
                            {"materialize", true}}
                            .dump(),
                    ctx)
                    .result.success);
    INFO(contract_guard.formatViolations());
    REQUIRE(contract_guard.ok());

    EntityId const first_cid = dm->resolveDataKey("lin_clk_tensor");
    REQUIRE(first_cid.isValid());
    std::mt19937_64 rng(0x4B02ULL);// NOLINT(cert-msc51-cpp)
    auto const rep_lin = verifyTensorDesignMetamorphicLineage(*dm, first_cid, rng, 6U);
    INFO(rep_lin.formatReport());
    CHECK(rep_lin.ok);

    // 5. Mode 3 WholesaleReplacement overwrite on "lin_clk_tensor" via design_json_path
    nlohmann::json const drv_spec = {
            {"tensor_key", "ignored_embedded_key"},
            {"row_source", {{"kind", "TimeFrame"}, {"time_key", "derived_ev_clk"}}},
            {"columns", {{{"name", "ana_drv"}, {"source_key", ana_keys.front()}}}}};
    auto const spec_path = scratch.rootDir() / "drv_spec.json";
    {
        std::ofstream ofs(spec_path);
        ofs << drv_spec.dump();
    }
    REQUIRE(dispatchBuildCommand(
                    "BuildTensorDesign",
                    nlohmann::json{
                            {"output_key", "lin_clk_tensor"},
                            {"design_json_path", spec_path.string()}}
                            .dump(),
                    ctx)
                    .result.success);
    INFO(contract_guard.formatViolations());
    REQUIRE(contract_guard.ok());
    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());

    EntityId const replaced_cid = dm->resolveDataKey("lin_clk_tensor");
    REQUIRE(replaced_cid.isValid());
    CHECK(replaced_cid != first_cid);
    auto const rep_drv = verifyTensorDesignMetamorphicLineage(*dm, replaced_cid, rng, 6U);
    INFO(rep_drv.formatReport());
    CHECK(rep_drv.ok);
}

TEST_CASE("ShadowOracle TensorDesign - Exhaustive canonical seed & preset sweep verifies Bucket 6 and Law M1",
          "[Entity][ShadowOracle][TensorDesign][Metamorphic]") {
    registerAllEnrolledCommandLibraries();

    std::mt19937_64 rng(0x4B10C0DEULL);// NOLINT(cert-msc51-cpp)
    auto const seeds = collectTensorDesignJsonSeeds();
    REQUIRE(seeds.size() >= 12U);

    std::size_t checked = 0U;
    std::size_t total_m1 = 0U;

    for (std::size_t idx = 0U; idx < seeds.size(); ++idx) {
        auto const & [spec_json, ws_spec] = seeds[idx];
        auto dm = std::make_shared<DataManager>();
        {
            commands::CommandGuard const guard;
            populateFuzzTensorDesignWorkspace(*dm, ws_spec);
        }

        CommandContractGuard contract_guard;
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &contract_guard;

        std::string const out_key = "seed_td_" + std::to_string(idx);
        auto const seq_res = dispatchBuildCommand(
                "BuildTensorDesign",
                nlohmann::json{
                        {"output_key", out_key},
                        {"inline_design_json", spec_json},
                        {"materialize", false}}
                        .dump(),
                ctx);
        REQUIRE(seq_res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());

        auto parsed_spec = parseAndExpandDesignSpecJson(spec_json);
        REQUIRE(parsed_spec.has_value());
        auto spec_val = parsed_spec.value_or(Neuralyzer::TensorDesign::DesignSpec{});
        spec_val.tensor_key = out_key;

        auto lazy_ptr = dm->getData<TensorData>(out_key);
        REQUIRE(lazy_ptr != nullptr);
        auto const inv_err = verifyDesignedTensorInvariants(*dm, spec_val, *lazy_ptr);
        INFO(inv_err.value_or(""));
        CHECK_FALSE(inv_err.has_value());

        EntityId const td_cid = dm->resolveDataKey(out_key);
        REQUIRE(td_cid.isValid());
        auto const meta = verifyTensorDesignMetamorphicLineage(*dm, td_cid, rng, 8U);
        INFO(meta.formatReport());
        CHECK(meta.ok);
        total_m1 += meta.law_m1_checks;
        ++checked;
    }

    // Also sweep declarative column presets through BuildTensorDesign
    {
        auto dm = std::make_shared<DataManager>();
        {
            commands::CommandGuard const guard;
            populateFuzzTensorDesignWorkspace(
                    *dm,
                    FuzzTensorDesignWorkspaceSpec{
                            .rng_seed = 88ULL,
                            .extra_clock_mode = 2U,
                            .upstream_hop_mode = 0U});
        }
        auto const iv_keys = dm->getKeys<DigitalIntervalSeries>();
        auto const ev_keys = dm->getKeys<DigitalEventSeries>();
        auto const ana_keys = dm->getKeys<AnalogTimeSeries>();
        auto const pt_keys = dm->getKeys<PointData>();
        REQUIRE_FALSE(iv_keys.empty());
        REQUIRE_FALSE(ev_keys.empty());
        REQUIRE_FALSE(ana_keys.empty());
        REQUIRE_FALSE(pt_keys.empty());

        nlohmann::json const preset_doc = {
                {"tensor_key", "all_presets_tensor"},
                {"row_source", {{"kind", "DataContainer"}, {"data_key", iv_keys.front()}}},
                {"columns",
                 nlohmann::json::array(
                         {{{"preset", "mean_value"},
                           {"parameters",
                            {{"source_key", ana_keys.front()}, {"output_name", "m_val"}}}},
                          {{"preset", "event_count"},
                           {"row_modifier", "window_around_interval_start"},
                           {"parameters",
                            {{"source_key", ev_keys.front()},
                             {"output_name", "e_cnt"},
                             {"pre", 4},
                             {"post", 8}}}},
                          {{"preset", "event_presence"},
                           {"parameters",
                            {{"source_key", ev_keys.front()}, {"output_name", "e_pres"}}}},
                          {{"preset", "analog_sample"},
                           {"row_modifier", "interval_start"},
                           {"parameters",
                            {{"source_key", ana_keys.front()}, {"output_name", "a_smp"}}}},
                          {{"preset", "point_xy"},
                           {"row_modifier", "interval_start"},
                           {"parameters",
                            {{"source_key", pt_keys.front()}, {"name_prefix", "p"}}}},
                          {{"preset", "multi_point_xy"},
                           {"row_modifier", "interval_start"},
                           {"parameters",
                            {{"source_keys", nlohmann::json::array({pt_keys.front()})}}}},
                          {{"preset", "trial_relative_event_count"},
                           {"row_modifier", "bind_interval_start"},
                           {"parameters",
                            {{"source_key", ev_keys.front()},
                             {"output_name", "rel_cnt"},
                             {"window_start", -5.0},
                             {"window_end", 12.0}}}}})}};

        CommandContractGuard contract_guard;
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &contract_guard;

        REQUIRE(dispatchBuildCommand(
                        "BuildTensorDesign",
                        nlohmann::json{
                                {"output_key", "all_presets_tensor"},
                                {"inline_design", preset_doc}}
                                .dump(),
                        ctx)
                        .result.success);
        REQUIRE(contract_guard.ok());
        EntityId const preset_cid = dm->resolveDataKey("all_presets_tensor");
        REQUIRE(preset_cid.isValid());
        auto const preset_meta = verifyTensorDesignMetamorphicLineage(*dm, preset_cid, rng, 8U);
        INFO(preset_meta.formatReport());
        CHECK(preset_meta.ok);
        total_m1 += preset_meta.law_m1_checks;
    }

    CHECK(checked == seeds.size());
    CHECK(total_m1 > 0U);
}

TEST_CASE("ShadowOracle TensorDesign - Multi-clock & multi-hop randomized BuildTensorDesign contract & metamorphic fuzzer",
          "[Entity][ShadowOracle][TensorDesign][Metamorphic][fuzz]") {
    registerAllEnrolledCommandLibraries();

    auto const env = FuzzCampaignEnv::fromEnvironment();
    constexpr std::size_t kDefaultSeeds = 64U;
    constexpr std::size_t kDefaultDesignsPerSeed = 4U;
    constexpr std::uint64_t kDefaultBaseSeed = 0x5444'4200ULL;
    constexpr std::uint64_t kSuiteSalt = 0x5444'4655'5A5A'0005ULL;

    std::uint64_t const start_seed = env.resolveBaseSeed(kDefaultBaseSeed, kSuiteSalt);
    std::size_t const num_seeds = env.num_seeds.value_or(kDefaultSeeds);
    std::size_t const designs_per_seed =
            env.steps_per_seed.has_value()
                    ? resolveDesignsPerSeed(*env.steps_per_seed)
                    : kDefaultDesignsPerSeed;
    std::size_t const max_unique_failures =
            std::max<std::size_t>(1U, env.max_unique_failures.value_or(1U));

    std::vector<std::string> const design_modes = {
            "DataContainerRows",
            "TimeFrameRows",
            "EntityGroupRows",
            "UpstreamHopDerived",
            "CrossClockOffsets",
            "NegativeFaults"};
    std::vector<std::uint8_t> const empty_destructive_mask(design_modes.size(), 0U);

    SwarmPolicy const swarm_policy{
            .swarm_seed_fraction = env.swarm_fraction.value_or(0.50),
            .min_subset_size = 2U,
            .max_subset_size = 5U,
            .suppress_destructive_probability = 0.0};

    std::size_t const hw_threads = std::max<std::size_t>(1U, std::thread::hardware_concurrency());
    std::size_t num_workers = env.max_threads.value_or(0U);
    if (num_workers == 0U) {
        num_workers = std::min<std::size_t>(hw_threads, 8U);
    }
    num_workers = std::max<std::size_t>(1U, std::min(num_workers, num_seeds));

    env.logResolvedBanner(
            "TensorDesignFuzzCoverage",
            num_seeds,
            designs_per_seed,
            start_seed,
            swarm_policy.swarm_seed_fraction,
            num_workers,
            max_unique_failures);

    struct WorkerStats {
        std::size_t seeds_completed = 0;
        std::size_t swarm_seeds_executed = 0;
        std::size_t succeeded_builds = 0;
        std::size_t atomic_rejections = 0;
        std::size_t law_m1_checks = 0;
    };
    std::vector<WorkerStats> worker_stats(num_workers);

    std::atomic<bool> stop_requested{false};
    std::mutex failure_mutex;
    std::map<std::string, std::size_t> seen_failure_keys;
    std::vector<DeduplicatedSeedFailure> unique_failures;

    auto record_failure = [&](std::uint64_t const seed,
                              std::size_t const step,
                              std::string_view const phase,
                              std::string report_msg,
                              std::vector<std::string> swarm_verbs,
                              std::vector<std::string> trace) {
        std::string const key =
                normalizeFailureDedupKey("BuildTensorDesign", phase, report_msg);
        std::scoped_lock const lock(failure_mutex);
        if (auto const it = seen_failure_keys.find(key); it != seen_failure_keys.end()) {
            auto & rec = unique_failures[it->second];
            ++rec.duplicate_hits;
            if (seed < rec.first_seed) {
                rec.first_seed = seed;
                rec.failing_step = step;
                rec.failure_report = std::move(report_msg);
                rec.active_swarm_verbs = std::move(swarm_verbs);
                rec.failing_seed_trace = std::move(trace);
            }
            return;
        }
        if (unique_failures.size() < max_unique_failures) {
            seen_failure_keys.emplace(key, unique_failures.size());
            unique_failures.push_back(DeduplicatedSeedFailure{
                    .dedup_key = key,
                    .first_seed = seed,
                    .failing_step = step,
                    .duplicate_hits = 1U,
                    .failure_report = std::move(report_msg),
                    .active_swarm_verbs = std::move(swarm_verbs),
                    .failing_seed_trace = std::move(trace)});
        }
        if (unique_failures.size() >= max_unique_failures) {
            stop_requested.store(true, std::memory_order_relaxed);
        }
    };

    auto run_seed = [&](std::uint64_t const seed,
                        ScratchArtifactPool & scratch,
                        CommandContractGuard & contract_guard,
                        WorkerStats & stats) {
        scratch.resetForNextSeed();
        std::mt19937_64 rng(seed);
        auto const active_idx = selectSwarmVerbIndices(
                design_modes.size(), empty_destructive_mask, swarm_policy, rng);
        bool const is_swarm = active_idx.size() < design_modes.size();
        if (is_swarm) {
            ++stats.swarm_seeds_executed;
        }
        std::vector<std::string> active_verbs;
        bool has_hop = !is_swarm;
        bool has_cross_clock = !is_swarm;
        bool has_faults = !is_swarm;
        std::uint8_t row_kind_mask = is_swarm ? std::uint8_t{0x00U} : std::uint8_t{0x07U};
        if (is_swarm) {
            for (std::size_t const idx: active_idx) {
                active_verbs.push_back(design_modes[idx]);
                if (design_modes[idx] == "DataContainerRows") {
                    row_kind_mask |= 0x01U;
                } else if (design_modes[idx] == "TimeFrameRows") {
                    row_kind_mask |= 0x02U;
                } else if (design_modes[idx] == "EntityGroupRows") {
                    row_kind_mask |= 0x04U;
                }
                has_hop = has_hop || (design_modes[idx] == "UpstreamHopDerived");
                has_cross_clock = has_cross_clock || (design_modes[idx] == "CrossClockOffsets");
                has_faults = has_faults || (design_modes[idx] == "NegativeFaults");
            }
            if (row_kind_mask == 0U) {
                row_kind_mask = 0x07U;
            }
        }

        auto dm = std::make_shared<DataManager>();
        {
            commands::CommandGuard const guard;
            populateFuzzTensorDesignWorkspace(
                    *dm,
                    FuzzTensorDesignWorkspaceSpec{
                            .rng_seed = seed ^ 0xA5A5'5A5AULL,
                            .extra_clock_mode = has_cross_clock
                                                        ? static_cast<std::uint8_t>(rng() % 3ULL)
                                                        : std::uint8_t{0},
                            .upstream_hop_mode = has_hop
                                                         ? static_cast<std::uint8_t>(rng() % 5ULL)
                                                         : std::uint8_t{0}});
        }

        contract_guard.reset();
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &contract_guard;

        std::uint64_t serial = 1ULL;
        std::vector<std::string> trace;
        trace.reserve(designs_per_seed);
        double const fault_prob = has_faults ? 0.18 : 0.0;

        for (std::size_t d = 0U; d < designs_per_seed; ++d) {
            std::string const raw_json = synthesizeBuildTensorDesignCommandJson(
                    *dm, scratch, rng, serial, fault_prob, row_kind_mask);
            auto parsed = rfl::json::read<rfl::Generic>(raw_json);
            if (!parsed) {
                record_failure(
                        seed, d, "synthesize", "Invalid JSON: " + raw_json, active_verbs, trace);
                return;
            }

            commands::CommandDescriptor desc;
            desc.command_name = "BuildTensorDesign";
            desc.parameters = std::move(parsed.value());
            commands::CommandSequenceDescriptor seq;
            seq.commands.push_back(std::move(desc));
            auto const res = commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
            trace.push_back(
                    "design[" + std::to_string(d) + "] " + raw_json + " -> " +
                    (res.result.success ? "OK" : ("FAIL: " + res.result.error_message)));

            if (!contract_guard.ok()) {
                record_failure(
                        seed, d, "contract", contract_guard.formatViolations(), active_verbs, trace);
                return;
            }
            if (!res.result.success) {
                ++stats.atomic_rejections;
                continue;
            }
            ++stats.succeeded_builds;

            if (auto const inv = Neuralyzer::Entity::validateEntityInvariants(*dm); !inv.ok()) {
                record_failure(
                        seed, d, "invariants", inv.violations.front(), active_verbs, trace);
                return;
            }

            if (!res.result.affected_keys.empty()) {
                EntityId const td_cid = dm->resolveDataKey(res.result.affected_keys.front());
                if (td_cid.isValid()) {
                    auto const meta =
                            verifyTensorDesignMetamorphicLineage(*dm, td_cid, rng, 6U);
                    stats.law_m1_checks += meta.law_m1_checks;
                    if (!meta.ok) {
                        record_failure(
                                seed, d, "metamorphic", meta.formatReport(), active_verbs, trace);
                        return;
                    }
                }
            }
        }
        ++stats.seeds_completed;
    };

    struct WorkerSlice {
        std::size_t worker_idx = 0;
        std::size_t s_begin = 0;
        std::size_t s_end = 0;
    };
    auto run_worker = [&](WorkerSlice const slice) {
        WorkerStats & stats = worker_stats[slice.worker_idx];
        ScratchArtifactPool scratch(
                "td_cov_w" + std::to_string(slice.worker_idx), /*seed_baseline=*/false);
        CommandContractGuard contract_guard;
        for (std::size_t s = slice.s_begin; s < slice.s_end; ++s) {
            if (stop_requested.load(std::memory_order_relaxed)) {
                return;
            }
            run_seed(start_seed + static_cast<std::uint64_t>(s), scratch, contract_guard, stats);
        }
    };

    if (num_workers <= 1U) {
        run_worker(WorkerSlice{.worker_idx = 0U, .s_begin = 0U, .s_end = num_seeds});
    } else {
        std::vector<std::thread> pool;
        pool.reserve(num_workers);
        std::size_t const chunk = (num_seeds + num_workers - 1U) / num_workers;
        for (std::size_t w = 0U; w < num_workers; ++w) {
            std::size_t const s_begin = w * chunk;
            std::size_t const s_end = std::min(num_seeds, s_begin + chunk);
            if (s_begin >= s_end) {
                break;
            }
            pool.emplace_back(
                    run_worker,
                    WorkerSlice{.worker_idx = w, .s_begin = s_begin, .s_end = s_end});
        }
        for (std::thread & t: pool) {
            t.join();
        }
    }

    if (!unique_failures.empty()) {
        std::ranges::sort(
                unique_failures,
                [](DeduplicatedSeedFailure const & a, DeduplicatedSeedFailure const & b) {
                    return a.first_seed < b.first_seed;
                });
        INFO(formatDeduplicatedFailures(unique_failures, design_modes.size(), "design_modes"));
        REQUIRE(unique_failures.empty());
    }

    std::size_t total_completed = 0U;
    std::size_t total_succeeded = 0U;
    std::size_t total_m1 = 0U;
    for (WorkerStats const & ws: worker_stats) {
        total_completed += ws.seeds_completed;
        total_succeeded += ws.succeeded_builds;
        total_m1 += ws.law_m1_checks;
    }

    REQUIRE(total_completed == num_seeds);
    CHECK(total_succeeded > 0U);
    CHECK(total_m1 > 0U);
}

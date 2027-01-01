/**
 * @file DataObjectMethodTable.test.cpp
 * @brief Completeness, exhaustive smoke, and 1,000-seed randomized fuzz tests for DataObjectMethodTable<T>
 *
 * Verifies DataObjectMethodTable<T> contract coverage and throughput:
 * 1. Declarative catalog completeness across all 7 DataObject types (PointData, LineData,
 *    MaskData, DigitalEventSeries, DigitalIntervalSeries, AnalogTimeSeries, TensorData)
 *    and all 6 local IdentityContract buckets (Buckets 0-5).
 * 2. Deterministic per-entry live verification (runExhaustiveMethodTableSmokeSweep).
 * 3. 1,000-seed x 52-step = 52,000-operation randomized state-machine fuzz gate under ASan
 *    within the < 1.5 s latency budget.
 */

#include "oracle_v2/DataObjectMethodTable.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "oracle_v2/MethodTableFuzzer.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::OracleV2::DataObjectMethodTable;
using Neuralyzer::Entity::OracleV2::listAllDataObjectMethods;
using Neuralyzer::Entity::OracleV2::MethodFuzzConfig;
using Neuralyzer::Entity::OracleV2::runExhaustiveMethodTableSmokeSweep;
using Neuralyzer::Entity::OracleV2::runMethodTableFuzzSuite;

TEST_CASE("ShadowOracle - DataObjectMethodTable completeness and exhaustive per-entry contract sweep",
          "[entity][oracle_v2][method_table]") {
    REQUIRE(DataObjectMethodTable<PointData>::entries().size() == 15U);
    REQUIRE(DataObjectMethodTable<LineData>::entries().size() == 15U);
    REQUIRE(DataObjectMethodTable<MaskData>::entries().size() == 15U);
    REQUIRE(DataObjectMethodTable<DigitalEventSeries>::entries().size() == 9U);
    REQUIRE(DataObjectMethodTable<DigitalIntervalSeries>::entries().size() == 10U);
    REQUIRE(DataObjectMethodTable<AnalogTimeSeries>::entries().size() == 4U);
    REQUIRE(DataObjectMethodTable<TensorData>::entries().size() == 8U);

    auto const catalog = listAllDataObjectMethods();
    REQUIRE(catalog.size() == 76U);

    std::set<std::string> unique_qualified_names;
    std::set<IdentityContract> covered_contracts;
    for (auto const & desc: catalog) {
        REQUIRE_FALSE(desc.type_name.empty());
        REQUIRE_FALSE(desc.method_name.empty());
        std::string const qualified =
                std::string(desc.type_name) + "::" + std::string(desc.method_name);
        CHECK(unique_qualified_names.insert(qualified).second);
        covered_contracts.insert(desc.declared_contract);
    }
    REQUIRE(unique_qualified_names.size() == catalog.size());

    // All 6 container-level buckets (0..5) must be represented in the declarative tables
    CHECK(covered_contracts.contains(IdentityContract::IdentityInvariant));
    CHECK(covered_contracts.contains(IdentityContract::InPlaceValueMutation));
    CHECK(covered_contracts.contains(IdentityContract::PureMint));
    CHECK(covered_contracts.contains(IdentityContract::MonotonicTombstone));
    CHECK(covered_contracts.contains(IdentityContract::PartitionTransfer));
    CHECK(covered_contracts.contains(IdentityContract::CoalesceOrBranch));

    auto const sweep = runExhaustiveMethodTableSmokeSweep();
    INFO(sweep.formatFailure());
    REQUIRE(sweep.ok);
    REQUIRE(sweep.seeds_completed == 1U);
    CHECK(sweep.live_invariant_audits_run == sweep.total_operations_executed);

    // Every single catalog entry must have been invoked and verified during the smoke sweep
    for (std::string const & qualified: unique_qualified_names) {
        INFO("Missing smoke execution for " << qualified);
        CHECK(sweep.executions_by_qualified_method.contains(qualified));
    }
}

TEST_CASE("ShadowOracle - 1000-seed randomized method-bucket fuzzer executes 50k+ operations under 1.5s budget",
          "[entity][oracle_v2][method_table][fuzz]") {
    using Neuralyzer::TestStochastic::FuzzCampaignEnv;

    auto const env = FuzzCampaignEnv::fromEnvironment();
    constexpr std::size_t kDefaultSeeds = 1000U;
    constexpr std::size_t kDefaultSteps = 52U;
    constexpr std::uint64_t kSuiteSalt = 0x4D54'4655'5A5A'0002ULL;

    MethodFuzzConfig config{
            .start_seed = env.resolveBaseSeed(1ULL, kSuiteSalt),
            .num_seeds = env.num_seeds.value_or(kDefaultSeeds),
            .steps_per_seed = env.steps_per_seed.value_or(kDefaultSteps),
            .live_invariant_stride = env.steps_per_seed.value_or(kDefaultSteps)};
    if (env.swarm_fraction.has_value()) {
        config.swarm_policy.swarm_seed_fraction = *env.swarm_fraction;
    }
    if (env.max_threads.has_value()) {
        config.worker_threads = *env.max_threads;
    }
    if (env.max_unique_failures.has_value()) {
        config.max_unique_failures = *env.max_unique_failures;
    }
    env.logResolvedBanner(
            "DataObjectMethodTable",
            config.num_seeds,
            config.steps_per_seed,
            config.start_seed,
            config.swarm_policy.swarm_seed_fraction,
            config.worker_threads,
            config.max_unique_failures);

    auto const report = runMethodTableFuzzSuite(config);
    INFO(report.formatFailure());
    REQUIRE(report.ok);
    REQUIRE(report.seeds_completed == config.num_seeds);
    REQUIRE(report.total_operations_executed == config.num_seeds * config.steps_per_seed);
    REQUIRE(report.live_invariant_audits_run >= config.num_seeds);

    if (!env.isExtendedOrSingleSeedRun(kDefaultSeeds, kDefaultSteps) &&
        config.swarm_policy.swarm_seed_fraction < 1.0) {
        REQUIRE(report.live_invariant_audits_run == 1'000U);
        if (config.swarm_policy.swarm_seed_fraction > 0.0) {
            CHECK(report.swarm_seeds_executed > 0U);
        }

        // Confirm all 6 local buckets (0..5) and every registered method entry were exercised
        CHECK(report.executions_by_contract.contains(IdentityContract::IdentityInvariant));
        CHECK(report.executions_by_contract.contains(IdentityContract::InPlaceValueMutation));
        CHECK(report.executions_by_contract.contains(IdentityContract::PureMint));
        CHECK(report.executions_by_contract.contains(IdentityContract::MonotonicTombstone));
        CHECK(report.executions_by_contract.contains(IdentityContract::PartitionTransfer));
        CHECK(report.executions_by_contract.contains(IdentityContract::CoalesceOrBranch));

        for (auto const & desc: listAllDataObjectMethods()) {
            std::string const qualified =
                    std::string(desc.type_name) + "::" + std::string(desc.method_name);
            INFO("Method entry was never sampled across 52,000 fuzz steps: " << qualified);
            CHECK(report.executions_by_qualified_method.contains(qualified));
        }

        // Performance invariant: 1,000-seed x 52-step = 52,000+ operations must finish in < 1.5 s under ASan
        INFO("Elapsed wall-clock time for 52,000 ASan-instrumented operations: "
             << report.elapsed_ms << " ms");
        CHECK(report.elapsed_ms < 1500.0);
    }
}

TEST_CASE("ShadowOracle - RaggedMethodTable reverse lookup respects shorter rebound TimeFrame bounds",
          "[entity][oracle_v2][method_table]") {
    Neuralyzer::Entity::OracleV2::MethodFuzzSession session;
    {
        commands::CommandGuard const guard;
        auto long_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50});
        auto short_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20});
        session.dm->removeTime(TimeKey("time"));
        session.dm->setTime(TimeKey("time"), long_tf);
        session.dm->setTime(TimeKey("short_clk"), short_tf);
        session.primary_clock = long_tf;
        session.secondary_clock = short_tf;

        auto pts = std::make_shared<PointData>();
        pts->setTimeFrame(long_tf);
        pts->addAtTime(ClockTicks{10}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        pts->addAtTime(ClockTicks{50}, Point2D<float>{3.0f, 4.0f}, NotifyObservers::No);
        session.dm->setData("pts_a", pts, TimeKey("time"));

        // Rebind pts_a to a 3-frame clock so frame 5 lies out of bounds while frame 1 stays in bounds
        REQUIRE(session.dm->setTimeKey("pts_a", TimeKey("short_clk")));
    }

    Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto(
            *session.dm, session.current_snapshot);

    auto pts = session.dm->getData<PointData>("pts_a");
    REQUIRE(pts != nullptr);

    auto const entries = DataObjectMethodTable<PointData>::entries();
    auto const lookup_it = std::ranges::find_if(entries, [](auto const & entry) {
        return entry.method_name == "getDataByEntityId_and_findTimeByEntityId";
    });
    REQUIRE(lookup_it != entries.end());

    std::mt19937_64 rng(0x51A0ULL);// NOLINT(cert-msc51-cpp)
    for (int i = 0; i < 32; ++i) {
        CHECK_NOTHROW(lookup_it->invoke(session, "pts_a", *pts, rng));
    }
}

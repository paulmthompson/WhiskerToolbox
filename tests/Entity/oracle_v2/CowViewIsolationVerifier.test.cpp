/**
 * @file CowViewIsolationVerifier.test.cpp
 * @brief Unit, synthetic shared-buffer corruption, multi-clock TimeEntity, and 1,000-seed fuzz tests
 *
 * Verifies Copy-on-Write view isolation and multi-clock TimeEntity contracts:
 * 1. Law A3 (Frozen Copy-on-Write View Isolation): live pinned CoW views across DigitalEventSeries,
 *    DigitalIntervalSeries (Disjoint & Overlapping), AnalogTimeSeries, TensorColumnAnalogStorage,
 *    nested views-of-views, and shallow-copied TensorData stay bit-for-bit invariant across
 *    arbitrary parent mutations — while a 1-ULP or sign-bit (`+0.0f` -> `-0.0f`) shared-buffer
 *    leak immediately fails Law A3 with the exact pinned/current step indices.
 * 2. Multi-Clock TimeEntity Invariants: cross-clock namespace isolation, idempotent single/range
 *    registration under Bucket 2 PureMint, tombstone awareness in DataManager::resolveTimeEntity /
 *    getTimeIndicesInGroup(Converted), mixed-kind group invariance across container deletes/moves,
 *    and IdentityContractVerifier rejection of corrupted TimeEntity slots.
 * 3. End-to-End 1,000-Seed Fuzz Gate: 52,000 randomized operations + tens of thousands of Law A3
 *    CoW view checks + 4,000 multi-clock TimeEntity audits complete in < 1.5 s under ASan.
 */

#include "oracle_v2/CowViewIsolationVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "oracle_v2/ContainerDigest.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "oracle_v2/MethodTableFuzzer.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <bit>
#include <cstdint>
#include <memory>
#include <random>
#include <unordered_set>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::createSeededMethodFuzzSession;
using Neuralyzer::Entity::OracleV2::FrozenCowViewPool;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::MethodFuzzConfig;
using Neuralyzer::Entity::OracleV2::MethodFuzzSession;
using Neuralyzer::Entity::OracleV2::MultiClockTimeEntityTracker;
using Neuralyzer::Entity::OracleV2::RegistrySlotSnapshot;
using Neuralyzer::Entity::OracleV2::runMethodTableFuzzSuite;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::verifyContractTransition;

TEST_CASE("ShadowOracle - FrozenCowViewPool verifies CoW detach and catches 1-ULP or sign-bit shared-buffer leaks",
          "[entity][oracle_v2][cow][law_a3]") {
    commands::CommandGuard const guard;
    MethodFuzzSession session = createSeededMethodFuzzSession(0xC0FF'EE22ULL);
    DataManager & dm = *session.dm;

    SECTION("Pinned CoW views stay bit-for-bit invariant across parent mutations and ring-buffer eviction") {
        FrozenCowViewPool pool(4U);

        auto ev = dm.getData<DigitalEventSeries>("ev_a");
        auto iv_dis = dm.getData<DigitalIntervalSeries>("iv_dis_a");
        auto iv_ovl = dm.getData<DigitalIntervalSeries>("iv_ovl_a");
        auto ten_ord = dm.getData<TensorData>("ten_ord");
        REQUIRE(ev != nullptr);
        REQUIRE(iv_dis != nullptr);
        REQUIRE(iv_ovl != nullptr);
        REQUIRE(ten_ord != nullptr);

        // Pin 4 views across events, disjoint intervals, overlapping intervals, and TensorColumn slice
        pool.pinEventView(
                DigitalEventSeries::createFullView(ev),
                "ev_a",
                "DigitalEventSeries::createFullView",
                1U);
        pool.pinIntervalView(
                DigitalIntervalSeries::createFullView(iv_dis),
                "iv_dis_a",
                "DigitalIntervalSeries::createFullView(disjoint)",
                2U);
        pool.pinIntervalView(
                DigitalIntervalSeries::createFullView(iv_ovl),
                "iv_ovl_a",
                "DigitalIntervalSeries::createFullView(overlapping)",
                3U);

        std::shared_ptr<AnalogTimeSeries> sliced_col;
        {
            auto ts = TimeIndexStorageFactory::createDenseFromZero(ten_ord->numRows());
            auto col0 = AnalogTimeSeries::createFromStorage(
                    AnalogDataStorageWrapper(TensorColumnAnalogStorage(ten_ord, 0U)),
                    std::move(ts));
            col0->setTimeFrame(session.primary_clock);
            sliced_col = AnalogTimeSeries::createView(
                    col0,
                    session.primary_clock->getTimeAtIndex(TimeFrameIndex{0}),
                    session.primary_clock->getTimeAtIndex(TimeFrameIndex{2}));
        }
        pool.pinAnalogView(sliced_col, "ten_ord", "TensorColumnAnalogStorage::createView", 4U);
        REQUIRE(pool.size() == 4U);

        // Hammer every owning parent with destructive & reallocating mutations
        auto const ev_tf = ev->getTimeFrame();
        REQUIRE(ev_tf != nullptr);
        ev->addEvent(ev_tf->getTimeAtIndex(TimeFrameIndex{2}));
        ev->clear();
        ev->addEvent(ev_tf->getTimeAtIndex(TimeFrameIndex{29}));

        auto const iv_dis_tf = iv_dis->getTimeFrame();
        REQUIRE(iv_dis_tf != nullptr);
        iv_dis->addEvent(toClockTicksInterval(
                TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{30}}, *iv_dis_tf));// Coalesce all
        iv_dis->setEventAtTime(iv_dis_tf->getTimeAtIndex(TimeFrameIndex{15}), false);  // Split

        auto const iv_ovl_tf = iv_ovl->getTimeFrame();
        REQUIRE(iv_ovl_tf != nullptr);
        iv_ovl->addEvent(toClockTicksInterval(
                TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{20}}, *iv_ovl_tf));
        if (iv_ovl->size() > 0U) {
            (void) iv_ovl->removeInterval(
                    toClockTicksInterval(iv_ovl->getStoredInterval(0U), *iv_ovl_tf));
        }

        std::array<float, 2> const row_a{999.0f, -999.0f};
        ten_ord->setRow(0U, row_a);
        for (int r = 0; r < 16; ++r) {
            std::array<float, 2> const appended{static_cast<float>(r), -1.0f};
            ten_ord->appendRow(appended);
        }
        ten_ord->setData({42.0f, 43.0f, 44.0f, 45.0f}, {2U, 2U});

        REQUIRE_FALSE(pool.verifyAllPinnedViews(10U).has_value());

        // Pin a 5th view to verify bounded ring-buffer eviction
        pool.pinTensorSnapshot(
                std::make_shared<TensorData>(*ten_ord),
                "ten_ord",
                "TensorData::shallowCopy",
                11U);
        CHECK(pool.size() == 4U);
        CHECK(pool.totalPinnedCount() == 5U);
        std::array<float, 2> const row_b{-123.0f, -456.0f};
        ten_ord->setRow(0U, row_b);
        REQUIRE_FALSE(pool.verifyAllPinnedViews(12U).has_value());
    }

    SECTION("Pinned PointData, LineData, MaskData, and RaggedAnalogTimeSeries CoW views survive parent mutation and clearAll") {
        FrozenCowViewPool pool(8U);

        auto pts = dm.getData<PointData>("pts_a");
        auto lin = dm.getData<LineData>("line_a");
        auto msk = dm.getData<MaskData>("mask_a");
        REQUIRE(pts != nullptr);
        REQUIRE(lin != nullptr);
        REQUIRE(msk != nullptr);

        auto rb = RaggedAnalogTimeSeries::builder();
        rb.appendBatch(TimeFrameIndex{0}, std::vector<float>{+0.0f, 1.5f});
        rb.appendBatch(TimeFrameIndex{10}, std::vector<float>{2.5f, 3.5f, 4.5f});
        rb.appendBatch(TimeFrameIndex{20}, std::vector<float>{5.5f});
        auto rana = std::move(rb).build(session.primary_clock);
        dm.setData<RaggedAnalogTimeSeries>("rana_a", rana, TimeKey("time"));

        pool.pinPointView(PointData::createFullView(pts), "pts_a", "PointData::createFullView", 1U);
        pool.pinLineView(
                LineData::createView(lin, TimeFrameIndex{0}, TimeFrameIndex{20}),
                "line_a",
                "LineData::createView(range)",
                2U);
        pool.pinMaskView(
                MaskData::withTimeFrame(msk, session.secondary_clock),
                "mask_a",
                "MaskData::withTimeFrame",
                3U);
        pool.pinRaggedAnalogView(
                RaggedAnalogTimeSeries::createView(rana, TimeFrameIndex{0}, TimeFrameIndex{10}),
                "rana_a",
                "RaggedAnalogTimeSeries::createView(range)",
                4U);
        pool.pinRaggedAnalogView(
                RaggedAnalogTimeSeries::createFullView(rana),
                "rana_a",
                "RaggedAnalogTimeSeries::createFullView",
                5U);
        {
            auto outer = RaggedAnalogTimeSeries::createView(rana, TimeFrameIndex{0}, TimeFrameIndex{20});
            pool.pinRaggedAnalogView(
                    RaggedAnalogTimeSeries::createView(outer, TimeFrameIndex{10}, TimeFrameIndex{10}),
                    "rana_a",
                    "RaggedAnalogTimeSeries::createView(nested)",
                    6U);
        }
        pool.pinRaggedAnalogView(
                RaggedAnalogTimeSeries::withTimeFrame(rana, session.secondary_clock),
                "rana_a",
                "RaggedAnalogTimeSeries::withTimeFrame",
                7U);
        REQUIRE(pool.size() == 7U);

        pts->setImageSize(ImageSize{.width = 16, .height = 16});
        pts->changeImageSize(ImageSize{.width = 64, .height = 64});
        pts->clearAll(NotifyObservers::No);

        lin->setImageSize(ImageSize{.width = 16, .height = 16});
        lin->changeImageSize(ImageSize{.width = 32, .height = 32});
        lin->clearAll(NotifyObservers::No);

        msk->setImageSize(ImageSize{.width = 16, .height = 16});
        msk->changeImageSize(ImageSize{.width = 32, .height = 32});
        msk->clearAll(NotifyObservers::No);

        CHECK(rana->clearAtTime(
                session.primary_clock->getTimeAtIndex(TimeFrameIndex{0}), NotifyObservers::No));
        rana->addAtTime(
                session.primary_clock->getTimeAtIndex(TimeFrameIndex{0}),
                std::vector<float>{-0.0f, 99.0f},
                NotifyObservers::No);
        rana->addAtTime(
                session.primary_clock->getTimeAtIndex(TimeFrameIndex{10}),
                100.0f,
                NotifyObservers::No);
        CHECK(rana->clearAtTime(
                session.primary_clock->getTimeAtIndex(TimeFrameIndex{20}), NotifyObservers::No));
        for (int i = 0; i < 128; ++i) {
            rana->addAtTime(
                    ClockTicks{static_cast<int64_t>(300 + i)},
                    static_cast<float>(i),
                    NotifyObservers::No);
        }
        rana->clearAll(NotifyObservers::No);

        REQUIRE_FALSE(pool.verifyAllPinnedViews(10U).has_value());
    }

    SECTION("Synthetic 1-ULP and +0.0f -> -0.0f shared-buffer leaks immediately trip Law A3 with step diagnostics") {
        auto tensor = std::make_shared<TensorData>(
                TensorData::createOrdinal2D({0.0f, 10.0f, 20.0f, 30.0f}, 2U, 2U, {"c0", "c1"}));
        auto ts = TimeIndexStorageFactory::createDenseFromZero(2U);
        auto col_view = AnalogTimeSeries::createFromStorage(
                AnalogDataStorageWrapper(TensorColumnAnalogStorage(tensor, 0U)),
                std::move(ts));
        col_view->setTimeFrame(session.primary_clock);

        FrozenCowViewPool pool(4U);
        pool.pinAnalogView(col_view, "synthetic_tensor", "TensorColumnAnalogStorage", /*step=*/4U);
        pool.pinTensorSnapshot(
                std::make_shared<TensorData>(*tensor),
                "synthetic_tensor",
                "TensorData::shallowCopy",
                /*step=*/5U);
        REQUIRE_FALSE(pool.verifyAllPinnedViews(6U).has_value());

        // Simulate a broken CoW implementation that mutates shared storage in place without detaching:
        // Flip +0.0f -> -0.0f (equal under float `==`, different IEEE-754 sign bit!)
        auto * raw_shared_buf = const_cast<float *>(tensor->flatData().data());
        float const orig_val = raw_shared_buf[0];
        raw_shared_buf[0] = -0.0f;

        auto const sign_flip_err = pool.verifyAllPinnedViews(/*current_step=*/19U);
        REQUIRE(sign_flip_err.has_value());
        std::string const sign_flip_msg = sign_flip_err.value_or(std::string{});
        CHECK_THAT(sign_flip_msg, ContainsSubstring("Law A3"));
        CHECK_THAT(sign_flip_msg, ContainsSubstring("step 19"));
        CHECK_THAT(sign_flip_msg, ContainsSubstring("pinned at step 4"));
        CHECK_THAT(sign_flip_msg, ContainsSubstring("synthetic_tensor"));

        // Restore +0.0f -> passes again, then flip 1 ULP on cell[1]
        raw_shared_buf[0] = orig_val;
        REQUIRE_FALSE(pool.verifyAllPinnedViews(20U).has_value());

        auto const bits = std::bit_cast<std::uint32_t>(raw_shared_buf[1]);
        raw_shared_buf[1] = std::bit_cast<float>(bits ^ 1U);
        auto const ulp_err = pool.verifyAllPinnedViews(/*current_step=*/21U);
        REQUIRE(ulp_err.has_value());
        CHECK_THAT(ulp_err.value_or(std::string{}), ContainsSubstring("step 21"));
    }
}

TEST_CASE("ShadowOracle - Multi-clock TimeEntity namespace isolation, mixed-group conversion, and tombstone safety",
          "[entity][oracle_v2][time_entity][multi_clock]") {
    commands::CommandGuard const guard;
    MethodFuzzSession session = createSeededMethodFuzzSession(0x5220'71AEULL);
    std::mt19937_64 rng(0x5220'71AEULL);// NOLINT(cert-msc51-cpp)

    MultiClockTimeEntityTracker tracker;
    tracker.seedSessionTimeEntities(session, rng);
    REQUIRE_FALSE(tracker.verifyInvariants(session).has_value());

    DataManager & dm = *session.dm;

    // 1. Same frame index across "time", "fast_clk", and PointData("pts_a") never collides
    EntityId const t_primary_3 =
            Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("time"), TimeFrameIndex{3});
    EntityId const t_secondary_3 =
            Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("fast_clk"), TimeFrameIndex{3});
    REQUIRE(t_primary_3 != t_secondary_3);

    auto pts_a = dm.getData<PointData>("pts_a");
    REQUIRE(pts_a != nullptr);
    EntityId const pt_at_3 = pts_a->addAtTime(
            session.primary_clock->getTimeAtIndex(TimeFrameIndex{3}),
            Point2D<float>{1.0f, 2.0f},
            NotifyObservers::No);
    CHECK(pt_at_3 != t_primary_3);
    CHECK(pt_at_3 != t_secondary_3);
    CHECK_FALSE(Neuralyzer::Entity::resolveTimeEntity(dm, pt_at_3).has_value());

    session.current_snapshot = captureIdentitySnapshot(dm);
    (void) session.ledger.recordSnapshot(session.current_snapshot);

    // 2. Clock PureMint contract passes on both fresh and idempotent ensureTimeEntityIds()
    for (int i = 0; i < 6; ++i) {
        ContractTargetScope const clk_scope = tracker.executeRandomClockMintStep(session, rng);
        IdentitySnapshot const after = captureIdentitySnapshot(dm);
        auto const ver = verifyContractTransition(
                IdentityContract::PureMint,
                clk_scope,
                session.current_snapshot,
                after,
                session.ledger);
        INFO(ver.formatReport());
        REQUIRE(ver.ok());
        session.current_snapshot = after;
    }

    // 3. Clearing / deleting discrete entities co-resident in mixed groups leaves multi-clock TimeEntities intact
    std::unordered_set<EntityId> const all_pts_ids(
            session.current_snapshot.containers_by_key.at("pts_a").sorted_unique_ids.begin(),
            session.current_snapshot.containers_by_key.at("pts_a").sorted_unique_ids.end());
    (void) pts_a->clearByEntityIdsWithReceipt(all_pts_ids, NotifyObservers::No);
    dm.getData<DigitalEventSeries>("ev_a")->clear();
    session.current_snapshot = captureIdentitySnapshot(dm);
    (void) session.ledger.recordSnapshot(session.current_snapshot);
    REQUIRE_FALSE(tracker.verifyInvariants(session).has_value());

    // 4. Tombstoning a TimeEntity removes it from resolveTimeEntity() & getTimeIndicesInGroup(Converted)
    //    and is caught by MultiClockTimeEntityTracker::verifyInvariants()
    EntityId const victim_time_id =
            Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("time"), TimeFrameIndex{0});
    REQUIRE(Neuralyzer::Entity::resolveTimeEntity(dm, victim_time_id).has_value());
    dm.getEntityRegistry()->markDeleted(victim_time_id);
    CHECK_FALSE(Neuralyzer::Entity::resolveTimeEntity(dm, victim_time_id).has_value());

    session.current_snapshot = captureIdentitySnapshot(dm);
    auto const tomb_err = tracker.verifyInvariants(session);
    REQUIRE(tomb_err.has_value());
    CHECK_THAT(tomb_err.value_or(std::string{}), ContainsSubstring("unexpectedly tombstoned"));

    // 5. IdentityContractVerifier rejects corrupted live TimeEntity with non-zero local_index or unregistered clock
    IdentitySnapshot const clean_before = session.current_snapshot;
    IdentitySnapshot bad_after = clean_before;
    EntityId const live_secondary =
            Neuralyzer::Entity::ensureTimeEntityId(dm, TimeKey("fast_clk"), TimeFrameIndex{3});
    REQUIRE(live_secondary.id < bad_after.registry_slots_by_id.size());
    bad_after.registry_slots_by_id[live_secondary.id].local_index = 2;

    TombstoneLedger ledger_copy = session.ledger;
    auto const bad_local_idx_report = verifyContractTransition(
            IdentityContract::IdentityInvariant,
            ContractTargetScope::readOnly("corrupt_time_entity_local_index"),
            clean_before,
            bad_after,
            ledger_copy);
    CHECK_FALSE(bad_local_idx_report.ok());
    CHECK_THAT(bad_local_idx_report.formatReport(), ContainsSubstring("non-zero local_index"));
}

TEST_CASE("ShadowOracle - 1000-seed fuzzer enforces Law A3 CoW view isolation and multi-clock TimeEntity invariants under 1.5s budget",
          "[entity][oracle_v2][cow][time_entity][fuzz]") {
    using Neuralyzer::TestStochastic::FuzzCampaignEnv;

    auto const env = FuzzCampaignEnv::fromEnvironment();
    constexpr std::size_t kDefaultSeeds = 1000U;
    constexpr std::size_t kDefaultSteps = 52U;
    constexpr std::uint64_t kSuiteSalt = 0x434F'5746'5A5A'0003ULL;

    MethodFuzzConfig config{
            .start_seed = env.resolveBaseSeed(1001ULL, kSuiteSalt),
            .num_seeds = env.num_seeds.value_or(kDefaultSeeds),
            .steps_per_seed = env.steps_per_seed.value_or(kDefaultSteps),
            .live_invariant_stride = env.steps_per_seed.value_or(kDefaultSteps),
            .enable_cow_view_pool = true,
            .max_pinned_cow_views = 8U,
            .cow_pin_stride = 4U,
            .enable_multi_clock_time_entities = true,
            .multi_clock_audit_stride = 26U};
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
            "CowViewIsolationVerifier",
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
    CHECK(report.multi_clock_audits_run >= config.num_seeds);

    if (!env.isExtendedOrSingleSeedRun(kDefaultSeeds, kDefaultSteps)) {
        CHECK(report.cow_views_pinned > 4'000U);
        CHECK(report.cow_view_verifications_run > 20'000U);
        CHECK(report.multi_clock_audits_run == 2'000U);
        if (config.swarm_policy.swarm_seed_fraction > 0.0) {
            CHECK(report.swarm_seeds_executed > 0U);
        }

        INFO("Elapsed wall-clock time for 52,000 operations + Law A3 CoW pool + multi-clock audits: "
             << report.elapsed_ms << " ms");
        CHECK(report.elapsed_ms < 1500.0);
    }
}

TEST_CASE("ShadowOracle - ContainerDigest computes element counts, bit-exact digests, and ClockTicks windows",
          "[entity][oracle_v2][digest]") {
    using Neuralyzer::Entity::Lineage::ClockTicksWindow;
    using Neuralyzer::Entity::OracleV2::containerElementCount;
    using Neuralyzer::Entity::OracleV2::extractElementClockTicksWindows;
    using Neuralyzer::Entity::OracleV2::hashContainerBitExact;
    using Neuralyzer::Entity::OracleV2::hashElementsBitExact;

    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40});

    // AnalogTimeSeries: 1-ULP sensitivity + canonical -0.0f / +0.0f equivalence
    auto ana_a = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{0.0f, 1.5f, 3.25f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{4}});
    auto ana_b = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{-0.0f, 1.5f, 3.25f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{4}});
    auto ana_c = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{0.0f, std::nextafter(1.5f, 2.0f), 3.25f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{4}});

    DataTypeVariant const va{ana_a};
    DataTypeVariant const vb{ana_b};
    DataTypeVariant const vc{ana_c};

    REQUIRE(containerElementCount(va) == 3U);
    auto const da = hashElementsBitExact(va);
    auto const db = hashElementsBitExact(vb);
    auto const dc = hashElementsBitExact(vc);
    REQUIRE(da.size() == 3U);
    CHECK(da == db);
    CHECK(hashContainerBitExact(va) == hashContainerBitExact(vb));
    CHECK(da[0] == dc[0]);
    CHECK(da[1] != dc[1]);
    CHECK(da[2] == dc[2]);
    CHECK(hashContainerBitExact(va) != hashContainerBitExact(vc));

    auto const wins = extractElementClockTicksWindows(va, tf.get());
    REQUIRE(wins.size() == 3U);
    CHECK(wins[0] == ClockTicksWindow{.start = ClockTicks{0}, .end = ClockTicks{0}});
    CHECK(wins[1] == ClockTicksWindow{.start = ClockTicks{20}, .end = ClockTicks{20}});
    CHECK(wins[2] == ClockTicksWindow{.start = ClockTicks{40}, .end = ClockTicks{40}});

    // DigitalIntervalSeries: [start, end] ClockTicks window extraction
    auto iv = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{3}}});
    DataTypeVariant const viv{iv};
    REQUIRE(containerElementCount(viv) == 1U);
    auto const iv_wins = extractElementClockTicksWindows(viv, tf.get());
    REQUIRE(iv_wins.size() == 1U);
    CHECK(iv_wins[0] == ClockTicksWindow{.start = ClockTicks{10}, .end = ClockTicks{30}});
}

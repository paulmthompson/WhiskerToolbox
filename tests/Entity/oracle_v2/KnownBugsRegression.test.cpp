/**
 * @file KnownBugsRegression.test.cpp
 * @brief Entity & lineage known-bug regression suite verified via ShadowOracle v2 contracts
 *
 * - Track A Step 1.3 regressions (Bugs A, B1, B2, C, D1–D5, F, G — 17 test cases) are now
 *   fixed and permanently active as green regression gates.
 * - Track B Step 4.1 lineage regressions (Bugs E1, E2, E3 — 3 test cases) remain tagged
 *   `[!shouldfail]` until Track B Step 4.1 implements SoA survivor bitmasks and multi-hop composition.
 */

#include "oracle_v2/IdentityContractVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/LineageRegistry.hpp"
#include "Entity/Lineage/LineageTypes.hpp"
#include "Lineage/EntityResolver.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::Lineage::AllToOneByTime;
using Neuralyzer::Entity::Lineage::EntityMappedLineage;
using Neuralyzer::Entity::Lineage::EntityResolver;
using Neuralyzer::Entity::Lineage::ImplicitEntityMapping;
using Neuralyzer::Entity::Lineage::Source;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::verifyContractTransition;

template<typename RaggedT>
EntityId appendSample(RaggedT & series, TimeFrameIndex t, int seed_val) {
    if constexpr (std::is_same_v<RaggedT, PointData>) {
        return series.addAtTime(
                t,
                Point2D<float>{static_cast<float>(seed_val), static_cast<float>(seed_val + 1)},
                NotifyObservers::No);
    } else if constexpr (std::is_same_v<RaggedT, LineData>) {
        auto const x = static_cast<float>(seed_val);
        return series.addAtTime(
                t,
                Line2D{std::vector<float>{x, x + 1.0f}, std::vector<float>{0.0f, 1.0f}},
                NotifyObservers::No);
    } else {
        auto const x = static_cast<std::uint32_t>(seed_val);
        return series.addAtTime(
                t,
                Mask2D{std::vector<std::uint32_t>{x, x + 1U}, std::vector<std::uint32_t>{1U, 2U}},
                NotifyObservers::No);
    }
}

}// namespace

// ============================================================================
// Track A Step 1.3 Regressions (Bugs A, B, C, D, F, G)
// ============================================================================

TEMPLATE_TEST_CASE("KnownBug [Step 1.3 Bug A] - RaggedTimeSeries same-frame delete-then-addAtTime mints distinct EntityId",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<TestType>("ragged", TimeKey("time"));
    auto series = dm.getData<TestType>("ragged");

    EntityId const id0 = appendSample(*series, TimeFrameIndex{100}, 1);
    (void) appendSample(*series, TimeFrameIndex{100}, 2);
    (void) appendSample(*series, TimeFrameIndex{100}, 3);
    REQUIRE(series->clearByEntityId(id0, NotifyObservers::No));

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    (void) appendSample(*series, TimeFrameIndex{100}, 4);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::PureMint,
            ContractTargetScope::forTarget("ragged", "RaggedTimeSeries::addAtTime"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEMPLATE_TEST_CASE("KnownBug [Step 1.3 Bug B1] - RaggedTimeSeries moveByEntityIds rebinds EntityRegistry owner",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<TestType>("src", TimeKey("time"));
    dm.setData<TestType>("dst", TimeKey("time"));
    auto src = dm.getData<TestType>("src");
    auto dst = dm.getData<TestType>("dst");

    (void) appendSample(*dst, TimeFrameIndex{50}, 1);
    EntityId const id_src = appendSample(*src, TimeFrameIndex{50}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(src->moveByEntityIds(*dst, {id_src}, NotifyObservers::No) == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    ContractTargetScope scope =
            ContractTargetScope::forTransfer("src", "dst", "RaggedTimeSeries::moveByEntityIds");
    scope.check_registry_local_index = true;
    auto const report = verifyContractTransition(
            IdentityContract::PartitionTransfer, scope, before, after, ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug B2] - EntityRegistry rebind onto occupied timestamp preserves distinct primary tuples",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<PointData>("src", TimeKey("time"));
    dm.setData<PointData>("dst", TimeKey("time"));
    auto src = dm.getData<PointData>("src");
    auto dst = dm.getData<PointData>("dst");

    (void) appendSample(*dst, TimeFrameIndex{50}, 1);
    EntityId const id_src = appendSample(*src, TimeFrameIndex{50}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(src->moveByEntityIds(*dst, {id_src}, NotifyObservers::No) == 1);
    dm.getEntityRegistry()->rebindOwner(id_src, dst->containerId());
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::PartitionTransfer,
            ContractTargetScope::forTransfer("src", "dst", "EntityRegistry::rebindOwner"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug C] - DigitalEventSeries rebuildAllEntityIds registers event TimeFrameIndex values",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);

    auto loaded_events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{150}, TimeFrameIndex{420}});
    dm.setData("spikes", loaded_events, TimeKey("time"));

    IdentitySnapshot const after = captureIdentitySnapshot(dm);
    auto const report = verifyContractTransition(
            IdentityContract::PureMint,
            ContractTargetScope::forTarget("spikes", "DataManager::setData(DigitalEventSeries)"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug D1] - DigitalEventSeries removeEvent tombstones removed EntityId",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");
    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(events->removeEvent(TimeFrameIndex{10}));
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::MonotonicTombstone,
            ContractTargetScope::forTarget("events", "DigitalEventSeries::removeEvent"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug D2] - DigitalEventSeries clear tombstones all cleared EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");
    events->addEvent(TimeFrameIndex{10});
    events->addEvent(TimeFrameIndex{20});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    events->clear();
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::MonotonicTombstone,
            ContractTargetScope::forTarget("events", "DigitalEventSeries::clear"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEMPLATE_TEST_CASE("KnownBug [Step 1.3 Bug D3] - RaggedTimeSeries clearByEntityIds tombstones removed EntityIds",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<TestType>("ragged", TimeKey("time"));
    auto series = dm.getData<TestType>("ragged");

    EntityId const id0 = appendSample(*series, TimeFrameIndex{10}, 1);
    (void) appendSample(*series, TimeFrameIndex{20}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(series->clearByEntityIds({id0}, NotifyObservers::No) == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::MonotonicTombstone,
            ContractTargetScope::forTarget("ragged", "RaggedTimeSeries::clearByEntityIds"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug D4] - DigitalIntervalSeries removeInterval tombstones removed EntityId",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(intervals->removeInterval(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{70}}));
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::MonotonicTombstone,
            ContractTargetScope::forTarget("intervals", "DigitalIntervalSeries::removeInterval"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug D5] - DigitalIntervalSeries overlapping addEvent coalesce tombstones absorbed EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}});
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{18}, TimeFrameIndex{35}});
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::CoalesceOrBranch,
            ContractTargetScope::forTarget("intervals", "DigitalIntervalSeries::addEvent(coalesce)"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug F] - DigitalEventSeries moveByEntityIds skips occupied destination timestamps by default",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalEventSeries>("events_src", TimeKey("time"));
    dm.setData<DigitalEventSeries>("events_dst", TimeKey("time"));
    auto events_src = dm.getData<DigitalEventSeries>("events_src");
    auto events_dst = dm.getData<DigitalEventSeries>("events_dst");

    events_src->addEvent(TimeFrameIndex{20});
    events_dst->addEvent(TimeFrameIndex{20});
    EntityId const id_src_20 = events_src->getStoredEntityId(0);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    std::size_t const moved = events_src->moveByEntityIds(*events_dst, {id_src_20}, NotifyObservers::No);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::PartitionTransfer,
            ContractTargetScope::forTransfer(
                    "events_src", "events_dst", "DigitalEventSeries::moveByEntityIds"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(moved == 0);
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Step 1.3 Bug G] - DigitalIntervalSeries setEventAtTime(false) split tombstones parent and mints child EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{30}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    intervals->setEventAtTime(TimeFrameIndex{20}, false);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::CoalesceOrBranch,
            ContractTargetScope::forTarget("intervals", "DigitalIntervalSeries::setEventAtTime(false)"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("Step 1.3 Integration - Multi-step compaction, clearAtTime, partial event move, and interval trim/split across all 5 discrete types",
          "[entity][oracle_v2][regression][step1_3]") {
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::CommandGuard const command_guard;
    DataManager dm;
    std::vector<int> ticks(500);
    for (int i = 0; i < 500; ++i) {
        ticks[static_cast<std::size_t>(i)] = i;
    }
    dm.setTime(TimeKey("cam"), std::make_shared<TimeFrame>(ticks));

    dm.setData<PointData>("pts_a", TimeKey("cam"));
    dm.setData<PointData>("pts_b", TimeKey("cam"));
    dm.setData<LineData>("lines", TimeKey("cam"));
    dm.setData<MaskData>("masks", TimeKey("cam"));
    dm.setData<DigitalEventSeries>("ev_a", TimeKey("cam"));
    dm.setData<DigitalEventSeries>("ev_b", TimeKey("cam"));
    dm.setData<DigitalIntervalSeries>("iv_disjoint", TimeKey("cam"));
    dm.setData("iv_overlap", DigitalIntervalSeries::createOverlapping({}), TimeKey("cam"));

    auto pts_a = dm.getData<PointData>("pts_a");
    auto pts_b = dm.getData<PointData>("pts_b");
    auto lines = dm.getData<LineData>("lines");
    auto masks = dm.getData<MaskData>("masks");
    auto ev_a = dm.getData<DigitalEventSeries>("ev_a");
    auto ev_b = dm.getData<DigitalEventSeries>("ev_b");
    auto iv_disjoint = dm.getData<DigitalIntervalSeries>("iv_disjoint");
    auto iv_overlap = dm.getData<DigitalIntervalSeries>("iv_overlap");

    TombstoneLedger ledger;

    // 1. Populate multi-sibling frame in pts_a and pts_b, move middle sibling, then re-append to pts_a
    EntityId const pa0 = appendSample(*pts_a, TimeFrameIndex{40}, 1);
    EntityId const pa1 = appendSample(*pts_a, TimeFrameIndex{40}, 2);
    EntityId const pa2 = appendSample(*pts_a, TimeFrameIndex{40}, 3);
    (void) appendSample(*pts_b, TimeFrameIndex{40}, 10);
    (void) pa0;
    (void) pa2;

    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(pts_a->moveByEntityIds(*pts_b, {pa1}, NotifyObservers::No) == 1);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope =
                ContractTargetScope::forTransfer("pts_a", "pts_b", "PointData::moveByEntityIds");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PartitionTransfer, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        (void) appendSample(*pts_a, TimeFrameIndex{40}, 4);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTarget("pts_a", "PointData::addAtTime");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 2. clearAtTime on LineData and MaskData tombstones all cleared elements and permits clean re-append
    (void) appendSample(*lines, TimeFrameIndex{75}, 1);
    (void) appendSample(*lines, TimeFrameIndex{75}, 2);
    (void) appendSample(*masks, TimeFrameIndex{75}, 1);
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(lines->clearAtTime(
                TimeIndexAndFrame{TimeFrameIndex{75}, dm.getTime(TimeKey("cam")).get()},
                NotifyObservers::No));
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        auto const rep = verifyLiveContractTransition(
                dm,
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("lines", "LineData::clearAtTime"),
                s0,
                s1,
                ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        (void) appendSample(*lines, TimeFrameIndex{75}, 9);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTarget("lines", "LineData::addAtTime");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 3. Partial-collision DigitalEventSeries::moveByEntityIds moves free timestamp and leaves colliding one
    ev_a->addEvent(TimeFrameIndex{10});
    ev_a->addEvent(TimeFrameIndex{20});
    ev_b->addEvent(TimeFrameIndex{20});
    EntityId const ea10 = ev_a->getStoredEntityId(0);
    EntityId const ea20 = ev_a->getStoredEntityId(1);
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(ev_a->moveByEntityIds(*ev_b, {ea10, ea20}, NotifyObservers::No) == 1);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTransfer(
                "ev_a", "ev_b", "DigitalEventSeries::moveByEntityIds(partial)");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PartitionTransfer, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
        CHECK(ev_a->size() == 1);
        CHECK(ev_a->getStoredEntityId(0) == ea20);
        CHECK(ev_b->size() == 2);
    }

    // 4. DigitalIntervalSeries: setEventAtTime(true), left-edge trim, 1-tick erase, and overlapping remove+re-add
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        iv_disjoint->setEventAtTime(TimeFrameIndex{100}, true);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope =
                ContractTargetScope::forTarget("iv_disjoint", "setEventAtTime(100, true)");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        iv_disjoint->setEventAtTime(TimeFrameIndex{100}, false);// Erases 1-tick interval [100,100]
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        auto const rep = verifyLiveContractTransition(
                dm,
                IdentityContract::MonotonicTombstone,
                ContractTargetScope::forTarget("iv_disjoint", "setEventAtTime(100, false)"),
                s0,
                s1,
                ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    iv_overlap->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{80}});
    iv_overlap->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{90}});
    iv_overlap->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{100}});
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(iv_overlap->removeInterval(
                TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{80}}));
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope =
                ContractTargetScope::forTarget("iv_overlap", "Overlapping::removeInterval");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::MonotonicTombstone, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        iv_overlap->addEvent(TimeFrameInterval{TimeFrameIndex{60}, TimeFrameIndex{110}});
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope =
                ContractTargetScope::forTarget("iv_overlap", "Overlapping::addEvent");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
}

TEST_CASE("Step 1.4 Integration - DataManager::setData bulk registration acquires EntityRegistry mutex once for 200k masks",
          "[entity][oracle_v2][regression][step1_4]") {
    using Neuralyzer::Entity::validateEntityInvariants;

    commands::CommandGuard const command_guard;
    DataManager dm;
    EntityRegistry const * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    // Pre-build a 200,000-mask MaskData outside DataManager (with sentinel EntityId{0})
    constexpr std::size_t kNumMasks = 200'000U;
    std::vector<std::pair<TimeFrameIndex, Mask2D>> raw_masks;
    raw_masks.reserve(kNumMasks);
    Mask2D const tiny_mask{std::vector<std::uint32_t>{1U}, std::vector<std::uint32_t>{1U}};
    for (std::size_t i = 0; i < kNumMasks; ++i) {
        raw_masks.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i / 2U)}, tiny_mask);
    }
    auto masks = std::make_shared<MaskData>(std::move(raw_masks));

    std::uint64_t const locks_before_masks = reg->mutexLockCount();
    dm.setData("masks_200k", masks, TimeKey("time"));
    std::uint64_t const mask_lock_delta = reg->mutexLockCount() - locks_before_masks;

    // Exit Gate: 200k-mask registration in DataManager::setData acquires m_mutex 1 time
    REQUIRE(mask_lock_delta == 1U);
    REQUIRE(masks->getTotalEntryCount() == kNumMasks);

    // Also verify DigitalEventSeries and DigitalIntervalSeries bulk setData acquire m_mutex once each
    auto events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}});
    std::uint64_t const locks_before_events = reg->mutexLockCount();
    dm.setData("events_bulk", events, TimeKey("time"));
    REQUIRE(reg->mutexLockCount() - locks_before_events == 1U);

    auto intervals = std::make_shared<DigitalIntervalSeries>(
            std::vector<TimeFrameInterval>{
                    TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                    TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}});
    std::uint64_t const locks_before_intervals = reg->mutexLockCount();
    dm.setData("intervals_bulk", intervals, TimeKey("time"));
    REQUIRE(reg->mutexLockCount() - locks_before_intervals == 1U);

    auto const inv = validateEntityInvariants(dm);
    INFO("validateEntityInvariants violations count = " << inv.violations.size());
    REQUIRE(inv.ok());
}

// ============================================================================
// Track B Step 4.1 Lineage Regressions (Bug E1, E2, E3)
// ============================================================================

TEST_CASE("KnownBug [Step 4.1 Bug E1] - Implicit/Bitmask survivor lineage resolves by EntityId and position after drop",
          "[entity][lineage][oracle_v2][regression][!shouldfail]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");

    (void) appendSample(*masks, TimeFrameIndex{5}, 1);// mask 0 dropped by MaskToLine
    EntityId const mask_1_survived = appendSample(*masks, TimeFrameIndex{5}, 2);
    EntityId const line_0 = appendSample(*lines, TimeFrameIndex{5}, 2);

    dm.getLineageRegistry()->setLineage("masks", Source{});
    dm.getLineageRegistry()->setLineage(
            "lines",
            ImplicitEntityMapping{
                    .source_key = "masks",
                    .cardinality = ImplicitEntityMapping::Cardinality::OneToOne});

    EntityResolver const resolver(&dm);
    REQUIRE(resolver.resolveByEntityId("lines", line_0) == std::vector<EntityId>{mask_1_survived});
    REQUIRE(resolver.resolveToSource("lines", TimeFrameIndex{5}, 0) ==
            std::vector<EntityId>{mask_1_survived});
}

TEST_CASE("KnownBug [Step 4.1 Bug E2] - Two-hop positional resolveToRoot composes across EntityMappedLineage hops",
          "[entity][lineage][oracle_v2][regression][!shouldfail]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");

    EntityId const mask_1_survived = appendSample(*masks, TimeFrameIndex{5}, 2);
    EntityId const line_0 = appendSample(*lines, TimeFrameIndex{5}, 2);

    dm.getLineageRegistry()->setLineage("masks", Source{});
    dm.getLineageRegistry()->setLineage(
            "lines",
            EntityMappedLineage{
                    .source_key = "masks",
                    .entity_mapping = {{line_0, {mask_1_survived}}}});

    auto curv = std::make_shared<AnalogTimeSeries>(
            std::vector<std::pair<TimeFrameIndex, float>>{{TimeFrameIndex{5}, 1.0f}});
    dm.setData("curvature", curv, TimeKey("time"));
    dm.getLineageRegistry()->setLineage("curvature", AllToOneByTime{.source_key = "lines"});

    EntityResolver const resolver(&dm);
    REQUIRE(resolver.resolveToRoot("curvature", TimeFrameIndex{5}, 0) ==
            std::vector<EntityId>{mask_1_survived});
}

TEST_CASE("KnownBug [Step 4.1 Bug E3] - EntityResolver::resolveByEntityIdToRoot traverses multi-hop chains to root",
          "[entity][lineage][oracle_v2][regression][!shouldfail]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    dm.setData<LineData>("resampled_lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");
    auto resampled = dm.getData<LineData>("resampled_lines");

    EntityId const mask_root = appendSample(*masks, TimeFrameIndex{5}, 1);
    EntityId const line_mid = appendSample(*lines, TimeFrameIndex{5}, 2);
    EntityId const line_leaf = appendSample(*resampled, TimeFrameIndex{5}, 3);

    dm.getLineageRegistry()->setLineage("masks", Source{});
    dm.getLineageRegistry()->setLineage(
            "lines",
            EntityMappedLineage{
                    .source_key = "masks",
                    .entity_mapping = {{line_mid, {mask_root}}}});
    dm.getLineageRegistry()->setLineage(
            "resampled_lines",
            EntityMappedLineage{
                    .source_key = "lines",
                    .entity_mapping = {{line_leaf, {line_mid}}}});

    EntityResolver const resolver(&dm);
    REQUIRE(resolver.resolveByEntityIdToRoot("resampled_lines", line_leaf) ==
            std::vector<EntityId>{mask_root});
}

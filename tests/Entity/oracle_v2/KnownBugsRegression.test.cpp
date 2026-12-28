/**
 * @file KnownBugsRegression.test.cpp
 * @brief Entity & lineage known-bug regression suite verified via ShadowOracle v2 contracts
 *
 * - Owning-storage & EntityRegistry regressions (Bugs A, B1, B2, C, D1–D5, F, G — 17 test cases)
 *   are permanently active as green regression gates.
 * - Multi-hop & survivor lineage regressions (Bugs E1, E2, E3 — 3 test cases) are permanently
 *   active as green regression gates via `ProvenanceDag` `OpNode` mappings and `IPayloadProvider`.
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
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::Lineage::AffineBijection1To1;
using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::Lineage::OpNode;
using Neuralyzer::Entity::Lineage::OpOutputEdge;
using Neuralyzer::Entity::Lineage::StepRecipe;
using Neuralyzer::Entity::Lineage::TimeGroupedMapping;
using Neuralyzer::Entity::Lineage::TimeGroupKind;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::verifyContractTransition;

std::shared_ptr<TimeFrame> makeLinearTimeFrame(int count) {
    std::vector<int> ticks(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ticks[static_cast<std::size_t>(i)] = i;
    }
    return std::make_shared<TimeFrame>(std::move(ticks));
}

template<typename RaggedT>
EntityId appendSample(RaggedT & series, ClockTicks t, int seed_val) {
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
// Owning-Storage & Registry Synchronization Regressions (Bugs A, B, C, D, F, G)
// ============================================================================

TEMPLATE_TEST_CASE("KnownBug [Bug A] - RaggedTimeSeries same-frame delete-then-addAtTime mints distinct EntityId",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<TestType>("ragged", TimeKey("time"));
    auto series = dm.getData<TestType>("ragged");

    EntityId const id0 = appendSample(*series, ClockTicks{100}, 1);
    (void) appendSample(*series, ClockTicks{100}, 2);
    (void) appendSample(*series, ClockTicks{100}, 3);
    REQUIRE(series->clearByEntityId(id0, NotifyObservers::No));

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    (void) appendSample(*series, ClockTicks{100}, 4);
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

TEMPLATE_TEST_CASE("KnownBug [Bug B1] - RaggedTimeSeries moveByEntityIdsWithReceipt rebinds EntityRegistry owner",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<TestType>("src", TimeKey("time"));
    dm.setData<TestType>("dst", TimeKey("time"));
    auto src = dm.getData<TestType>("src");
    auto dst = dm.getData<TestType>("dst");

    (void) appendSample(*dst, ClockTicks{50}, 1);
    EntityId const id_src = appendSample(*src, ClockTicks{50}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(src->moveByEntityIdsWithReceipt(*dst, {id_src}, NotifyObservers::No).moved_count == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    ContractTargetScope scope =
            ContractTargetScope::forTransfer("src", "dst", "RaggedTimeSeries::moveByEntityIdsWithReceipt");
    scope.check_registry_local_index = true;
    auto const report = verifyContractTransition(
            IdentityContract::PartitionTransfer, scope, before, after, ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Bug B2] - EntityRegistry rebind onto occupied timestamp preserves distinct primary tuples",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<PointData>("src", TimeKey("time"));
    dm.setData<PointData>("dst", TimeKey("time"));
    auto src = dm.getData<PointData>("src");
    auto dst = dm.getData<PointData>("dst");

    (void) appendSample(*dst, ClockTicks{50}, 1);
    EntityId const id_src = appendSample(*src, ClockTicks{50}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(src->moveByEntityIdsWithReceipt(*dst, {id_src}, NotifyObservers::No).moved_count == 1);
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

TEST_CASE("KnownBug [Bug C] - DigitalEventSeries rebuildAllEntityIds registers event TimeFrameIndex values",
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

TEST_CASE("KnownBug [Bug D1] - DigitalEventSeries removeEvent tombstones removed EntityId",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");
    events->addEvent(ClockTicks{10});
    events->addEvent(ClockTicks{20});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(events->removeEvent(ClockTicks{10}));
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

TEST_CASE("KnownBug [Bug D2] - DigitalEventSeries clear tombstones all cleared EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalEventSeries>("events", TimeKey("time"));
    auto events = dm.getData<DigitalEventSeries>("events");
    events->addEvent(ClockTicks{10});
    events->addEvent(ClockTicks{20});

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

TEMPLATE_TEST_CASE("KnownBug [Bug D3] - RaggedTimeSeries clearByEntityIdsWithReceipt tombstones removed EntityIds",
                   "[entity][oracle_v2][regression]",
                   PointData, LineData, MaskData) {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<TestType>("ragged", TimeKey("time"));
    auto series = dm.getData<TestType>("ragged");

    EntityId const id0 = appendSample(*series, ClockTicks{10}, 1);
    (void) appendSample(*series, ClockTicks{20}, 2);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(series->clearByEntityIdsWithReceipt({id0}, NotifyObservers::No).removed_count == 1);
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::MonotonicTombstone,
            ContractTargetScope::forTarget("ragged", "RaggedTimeSeries::clearByEntityIdsWithReceipt"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Bug D4] - DigitalIntervalSeries removeInterval tombstones removed EntityId",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});
    intervals->addEvent(ClockTicksInterval{ClockTicks{60}, ClockTicks{70}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    REQUIRE(intervals->removeInterval(ClockTicksInterval{ClockTicks{60}, ClockTicks{70}}));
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

TEST_CASE("KnownBug [Bug D5] - DigitalIntervalSeries overlapping addEvent coalesce tombstones absorbed EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{20}});
    intervals->addEvent(ClockTicksInterval{ClockTicks{30}, ClockTicks{40}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    intervals->addEvent(ClockTicksInterval{ClockTicks{18}, ClockTicks{35}});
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

TEST_CASE("KnownBug [Bug F] - DigitalEventSeries moveByEntityIds skips occupied destination timestamps by default",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalEventSeries>("events_src", TimeKey("time"));
    dm.setData<DigitalEventSeries>("events_dst", TimeKey("time"));
    auto events_src = dm.getData<DigitalEventSeries>("events_src");
    auto events_dst = dm.getData<DigitalEventSeries>("events_dst");

    events_src->addEvent(ClockTicks{20});
    events_dst->addEvent(ClockTicks{20});
    EntityId const id_src_20 = events_src->getStoredEntityId(0);

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    std::size_t const moved =
            events_src->moveByEntityIdsWithReceipt(*events_dst, {id_src_20}, NotifyObservers::No).moved_count;
    IdentitySnapshot const after = captureIdentitySnapshot(dm);

    auto const report = verifyContractTransition(
            IdentityContract::PartitionTransfer,
            ContractTargetScope::forTransfer(
                    "events_src", "events_dst", "DigitalEventSeries::moveByEntityIdsWithReceipt"),
            before,
            after,
            ledger);
    INFO(report.formatReport());
    REQUIRE(moved == 0);
    REQUIRE(report.ok());
}

TEST_CASE("KnownBug [Bug G] - DigitalIntervalSeries setEventAtTime(false) split tombstones parent and mints child EntityIds",
          "[entity][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<DigitalIntervalSeries>("intervals", TimeKey("time"));
    auto intervals = dm.getData<DigitalIntervalSeries>("intervals");
    intervals->addEvent(ClockTicksInterval{ClockTicks{10}, ClockTicks{30}});

    TombstoneLedger ledger;
    IdentitySnapshot const before = captureIdentitySnapshot(dm);
    intervals->setEventAtTime(ClockTicks{20}, false);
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

TEST_CASE("KnownBug Integration - Multi-step compaction, clearAtTime, partial event move, and interval trim/split across all 5 discrete types",
          "[entity][oracle_v2][regression]") {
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
    EntityId const pa0 = appendSample(*pts_a, ClockTicks{40}, 1);
    EntityId const pa1 = appendSample(*pts_a, ClockTicks{40}, 2);
    EntityId const pa2 = appendSample(*pts_a, ClockTicks{40}, 3);
    (void) appendSample(*pts_b, ClockTicks{40}, 10);
    (void) pa0;
    (void) pa2;

    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(pts_a->moveByEntityIdsWithReceipt(*pts_b, {pa1}, NotifyObservers::No).moved_count == 1);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope =
                ContractTargetScope::forTransfer("pts_a", "pts_b", "PointData::moveByEntityIdsWithReceipt");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PartitionTransfer, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        (void) appendSample(*pts_a, ClockTicks{40}, 4);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTarget("pts_a", "PointData::addAtTime");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 2. clearAtTime on LineData and MaskData tombstones all cleared elements and permits clean re-append
    (void) appendSample(*lines, ClockTicks{75}, 1);
    (void) appendSample(*lines, ClockTicks{75}, 2);
    (void) appendSample(*masks, ClockTicks{75}, 1);
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(lines->clearAtTime(
                dm.getTime(TimeKey("cam"))->getTimeAtIndex(TimeFrameIndex{75}),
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
        (void) appendSample(*lines, ClockTicks{75}, 9);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTarget("lines", "LineData::addAtTime");
        scope.check_registry_local_index = true;
        auto const rep = verifyLiveContractTransition(
                dm, IdentityContract::PureMint, scope, s0, s1, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 3. Partial-collision DigitalEventSeries::moveByEntityIdsWithReceipt moves free timestamp and leaves colliding one
    ev_a->addEvent(ClockTicks{10});
    ev_a->addEvent(ClockTicks{20});
    ev_b->addEvent(ClockTicks{20});
    EntityId const ea10 = ev_a->getStoredEntityId(0);
    EntityId const ea20 = ev_a->getStoredEntityId(1);
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(ev_a->moveByEntityIdsWithReceipt(*ev_b, {ea10, ea20}, NotifyObservers::No).moved_count == 1);
        IdentitySnapshot const s1 = captureIdentitySnapshot(dm);
        ContractTargetScope scope = ContractTargetScope::forTransfer(
                "ev_a", "ev_b", "DigitalEventSeries::moveByEntityIdsWithReceipt(partial)");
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
        iv_disjoint->setEventAtTime(ClockTicks{100}, true);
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
        iv_disjoint->setEventAtTime(ClockTicks{100}, false);// Erases 1-tick interval [100,100]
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
    iv_overlap->addEvent(ClockTicksInterval{ClockTicks{60}, ClockTicks{80}});
    iv_overlap->addEvent(ClockTicksInterval{ClockTicks{60}, ClockTicks{90}});
    iv_overlap->addEvent(ClockTicksInterval{ClockTicks{60}, ClockTicks{100}});
    {
        IdentitySnapshot const s0 = captureIdentitySnapshot(dm);
        REQUIRE(iv_overlap->removeInterval(
                ClockTicksInterval{ClockTicks{60}, ClockTicks{80}}));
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
        iv_overlap->addEvent(ClockTicksInterval{ClockTicks{60}, ClockTicks{110}});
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

TEST_CASE("KnownBug Integration - DataManager::setData bulk registration acquires EntityRegistry mutex once for 200k masks",
          "[entity][oracle_v2][regression][batch]") {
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

    // Single-lock invariant: 200k-mask registration in DataManager::setData acquires m_mutex 1 time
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
// Multi-Hop & Survivor Lineage Regressions (Bug E1, E2, E3)
// ============================================================================

TEST_CASE("KnownBug [Bug E1] - Implicit/Bitmask survivor lineage resolves by EntityId and position after drop",
          "[entity][lineage][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");

    (void) appendSample(*masks, ClockTicks{5}, 1);// mask 0 dropped by MaskToLine
    EntityId const mask_1_survived = appendSample(*masks, ClockTicks{5}, 2);
    EntityId const line_0 = appendSample(*lines, ClockTicks{5}, 2);

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const lines_cid = dm.resolveDataKey("lines");
    std::array<std::size_t, 1> const survived{1U};

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {lines_cid, 0U},
                            .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(2U, survived)}},
                    .steps = {StepRecipe{.operation_name = "MaskToLine", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.resolveEntityToRootIds(line_0) == std::vector<EntityId>{mask_1_survived});
    REQUIRE(dm.resolveTimeElementToRootIds({lines_cid, 0U}, TimeFrameIndex{5}, 0U) ==
            std::vector<EntityId>{mask_1_survived});
}

TEST_CASE("KnownBug [Bug E2] - Two-hop positional resolveToRoot composes across survivor and reduction hops",
          "[entity][lineage][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");

    (void) appendSample(*masks, ClockTicks{5}, 1);// mask 0 dropped
    EntityId const mask_1_survived = appendSample(*masks, ClockTicks{5}, 2);
    EntityId const line_0 = appendSample(*lines, ClockTicks{5}, 2);
    (void) line_0;

    auto curv = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{1.0f},
            std::vector<TimeFrameIndex>{TimeFrameIndex{5}});
    dm.setData("curvature", curv, TimeKey("time"));

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const lines_cid = dm.resolveDataKey("lines");
    EntityId const curv_cid = dm.resolveDataKey("curvature");

    std::array<std::size_t, 1> const survived{1U};
    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {lines_cid, 0U},
                            .mapping = BitmaskSurvivor1To1::fromSurvivorIndices(2U, survived)}},
                    .steps = {StepRecipe{.operation_name = "MaskToLine", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {lines_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {curv_cid, 0U},
                            .mapping = TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime}}},
                    .steps = {StepRecipe{.operation_name = "MeanCurvature", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.resolveTimeElementToRootIds({curv_cid, 0U}, TimeFrameIndex{5}, 0U) ==
            std::vector<EntityId>{mask_1_survived});
}

TEST_CASE("KnownBug [Bug E3] - resolveEntityToRootIds traverses multi-hop chains to root",
          "[entity][lineage][oracle_v2][regression]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    dm.setTime(TimeKey("time"), makeLinearTimeFrame(200), /*overwrite=*/true);
    dm.setData<MaskData>("masks", TimeKey("time"));
    dm.setData<LineData>("lines", TimeKey("time"));
    dm.setData<LineData>("resampled_lines", TimeKey("time"));
    auto masks = dm.getData<MaskData>("masks");
    auto lines = dm.getData<LineData>("lines");
    auto resampled = dm.getData<LineData>("resampled_lines");

    EntityId const mask_root = appendSample(*masks, ClockTicks{5}, 1);
    EntityId const line_mid = appendSample(*lines, ClockTicks{5}, 2);
    EntityId const line_leaf = appendSample(*resampled, ClockTicks{5}, 3);
    (void) line_mid;

    EntityId const masks_cid = dm.resolveDataKey("masks");
    EntityId const lines_cid = dm.resolveDataKey("lines");
    EntityId const resampled_cid = dm.resolveDataKey("resampled_lines");

    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {masks_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {lines_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = 1U}}},
                    .steps = {StepRecipe{.operation_name = "MaskToLine", .params_json = "{}"}}}) !=
            0U);
    REQUIRE(dm.getEntityRegistry()->commitOpNode(OpNode{
                    .inputs = {OpInputEdge{.source = {lines_cid, 0U}, .kind = OpInputKind::DataContainer}},
                    .outputs = {OpOutputEdge{
                            .target = {resampled_cid, 0U},
                            .mapping = AffineBijection1To1{.element_count = 1U}}},
                    .steps = {StepRecipe{.operation_name = "ResampleLine", .params_json = "{}"}}}) !=
            0U);

    REQUIRE(dm.resolveEntityToRootIds(line_leaf) == std::vector<EntityId>{mask_root});
}

TEST_CASE("IPayloadProvider - 200k-element O(log N) flat-index lookup latency gate",
          "[entity][lineage][oracle_v2][perf]") {
    commands::CommandGuard const command_guard;
    constexpr std::size_t kCount = 200000;
    DataManager dm;

    std::vector<TimeFrameIndex> event_times;
    event_times.reserve(kCount);
    std::vector<TimeFrameInterval> disjoint_ivs;
    disjoint_ivs.reserve(kCount);
    std::vector<TimeFrameInterval> overlapping_ivs;
    overlapping_ivs.reserve(kCount);

    for (std::size_t i = 0; i < kCount; ++i) {
        auto const base = static_cast<std::int64_t>(i);
        event_times.emplace_back(base * 2);
        disjoint_ivs.push_back(
                TimeFrameInterval{TimeFrameIndex{base * 4}, TimeFrameIndex{base * 4 + 2}});
        overlapping_ivs.push_back(
                TimeFrameInterval{TimeFrameIndex{base * 2}, TimeFrameIndex{base * 2 + 5}});
    }

    dm.setData("events_200k", std::make_shared<DigitalEventSeries>(std::move(event_times)), TimeKey("time"));
    dm.setData("disjoint_200k", std::make_shared<DigitalIntervalSeries>(std::move(disjoint_ivs)), TimeKey("time"));
    dm.setData("overlap_200k", DigitalIntervalSeries::createOverlapping(std::move(overlapping_ivs)), TimeKey("time"));

    VersionedEntityId const ev_vid{.id = dm.resolveDataKey("events_200k"), .version = 0U};
    VersionedEntityId const dis_vid{.id = dm.resolveDataKey("disjoint_200k"), .version = 0U};
    VersionedEntityId const ov_vid{.id = dm.resolveDataKey("overlap_200k"), .version = 0U};

    // Warm up overlapping prefix_max_end cache once before measuring steady-state queries
    REQUIRE(dm.resolveFlatIndexAtTime(ov_vid, TimeFrameIndex{10}, 2U).has_value());

    constexpr int kQueries = 1000;
    auto const t0 = std::chrono::steady_clock::now();
    std::size_t matched_total = 0;
    for (int q = 0; q < kQueries; ++q) {
        std::int64_t const probe = (static_cast<std::int64_t>(q) * 397) % 399990;
        matched_total += dm.resolveFlatIndexAtTime(ev_vid, TimeFrameIndex{probe}, 0U).has_value() ? 1U : 0U;
        matched_total += dm.resolveFlatIndexAtTime(dis_vid, TimeFrameIndex{probe * 2}, 0U).has_value() ? 1U : 0U;
        matched_total += dm.resolveFlatIndexAtTime(ov_vid, TimeFrameIndex{probe}, 0U).has_value() ? 1U : 0U;
    }
    auto const elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
    double const ns_per_lookup =
            (static_cast<double>(elapsed_us) * 1000.0) / static_cast<double>(kQueries * 3);

    INFO("Average 200k-element lookup latency across 3,000 queries: " << ns_per_lookup << " ns/lookup");
    CHECK(matched_total > 0U);
    CHECK(ns_per_lookup < 10000.0);
}

TEST_CASE("DataManager - zero-copy owning spans preserve in-place revision carry-forward and container retirement",
          "[entity][lineage][oracle_v2]") {
    commands::CommandGuard const command_guard;
    DataManager dm;
    EntityRegistry const * reg = dm.getEntityRegistry();
    REQUIRE(reg != nullptr);

    auto events_v1 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}});
    auto const ev_write = dm.writeData(
            "events_rev",
            events_v1,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(ev_write.ok());
    EntityId const ev0 = events_v1->getStoredEntityId(0U);
    EntityId const ev1 = events_v1->getStoredEntityId(1U);
    EntityId const ev2 = events_v1->getStoredEntityId(2U);

    // Revise in place: drop t=20 (ev1), keep t=10 (ev0) and t=30 (ev2), mint fresh t=45
    auto events_v2 = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{10}, TimeFrameIndex{30}, TimeFrameIndex{45}});
    auto const ev_rev = dm.reviseDataInPlace(ev_write.container_id, events_v2);
    REQUIRE(ev_rev.ok());
    CHECK(events_v2->getStoredEntityId(0U) == ev0);
    CHECK(events_v2->getStoredEntityId(1U) == ev2);
    EntityId const ev3_minted = events_v2->getStoredEntityId(2U);
    CHECK(ev3_minted.isValid());
    CHECK(ev3_minted != ev1);
    CHECK_FALSE(reg->isAlive(ev1));

    // DigitalIntervalSeries start-anchored end-bound adjustment carries EntityId forward
    auto iv_v1 = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{10}},
            TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{25}}});
    auto const iv_write = dm.writeData(
            "intervals_rev",
            iv_v1,
            TimeKey("time"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    REQUIRE(iv_write.ok());
    EntityId const iv0 = iv_v1->getStoredEntityId(0U);
    EntityId const iv1 = iv_v1->getStoredEntityId(1U);

    auto iv_v2 = std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
            TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{14}},
            TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{35}}});
    auto const iv_rev = dm.reviseDataInPlace(iv_write.container_id, iv_v2);
    REQUIRE(iv_rev.ok());
    CHECK(iv_v2->getStoredEntityId(0U) == iv0);
    EntityId const iv2_minted = iv_v2->getStoredEntityId(1U);
    CHECK(iv2_minted.isValid());
    CHECK(iv2_minted != iv1);
    CHECK_FALSE(reg->isAlive(iv1));

    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(dm).ok());

    // Retiring both containers tombstones all owned element IDs + ContainerEntity slots
    REQUIRE(dm.deleteData("events_rev"));
    REQUIRE(dm.deleteData("intervals_rev"));
    CHECK_FALSE(reg->isAlive(ev_write.container_id));
    CHECK_FALSE(reg->isAlive(ev0));
    CHECK_FALSE(reg->isAlive(ev2));
    CHECK_FALSE(reg->isAlive(ev3_minted));
    CHECK_FALSE(reg->isAlive(iv_write.container_id));
    CHECK_FALSE(reg->isAlive(iv0));
    CHECK_FALSE(reg->isAlive(iv2_minted));
    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(dm).ok());
}

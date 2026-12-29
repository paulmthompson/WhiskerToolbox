/**
 * @file ragged_entity_integration.test.cpp
 * @brief Integration tests for copy/move-by-EntityID on RaggedTimeSeries types
 *
 * These tests require DataManager (heavy dependency) to wire up the
 * EntityRegistry. They verify that copyByEntityIdsWithReceipt /
 * moveByEntityIdsWithReceipt work correctly for every RaggedTimeSeries-derived
 * type.
 *
 * To add a new type, add a RaggedTestTraits specialization and append the
 * type to the TEMPLATE_TEST_CASE type lists below.
 */

#include "DataManager.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "fixtures/RaggedTestTraits.hpp"
#include "fixtures/entity_id.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <unordered_set>
#include <vector>

// ============================================================================
// Helper: create a DataManager with a standard timeframe, register source
// and target data objects of type T, and return a tuple for concise access.
// ============================================================================
template<typename T>
struct EntityTestFixture {
    std::unique_ptr<DataManager> dm;
    std::shared_ptr<T> source;
    std::shared_ptr<T> target;

    EntityTestFixture() {
        dm = std::make_unique<DataManager>();
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
        dm->setTime(TimeKey("test_time"), tf);
        dm->template setData<T>("source_data", TimeKey("test_time"));
        dm->template setData<T>("target_data", TimeKey("test_time"));
        source = dm->template getData<T>("source_data");
        target = dm->template getData<T>("target_data");
    }
};

// ============================================================================
// Copy by EntityID
// ============================================================================
TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - Copy by EntityID",
                   "[ragged][entity][copy][integration]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    // Populate source: 2 items at t=10, 1 at t=20
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample2());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample3());

    SECTION("Basic copy — single time") {
        auto ids_10_view = fx.source->getEntityIdsAtTime(ClockTicks{10});
        std::vector<EntityId> ids_10(ids_10_view.begin(), ids_10_view.end());
        REQUIRE(ids_10.size() == 2);

        std::unordered_set<EntityId> const id_set(ids_10.begin(), ids_10.end());
        std::size_t const copied =
                fx.source->copyByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No).copied_count;

        REQUIRE(copied == 2);

        // Source unchanged
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(fx.source->getAtTime(ClockTicks{20}).size() == 1);

        // Target has copies
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).empty());

        // Target entity IDs differ from source
        auto target_ids = get_all_entity_ids(*fx.target);
        REQUIRE(target_ids.size() == 2);
        REQUIRE(target_ids != ids_10);
    }

    SECTION("Copy — mixed times") {
        auto ids_10 = fx.source->getEntityIdsAtTime(ClockTicks{10});
        auto ids_20 = fx.source->getEntityIdsAtTime(ClockTicks{20});

        std::vector<EntityId> mixed = {ids_10[0], ids_20[0]};
        std::unordered_set<EntityId> const id_set(mixed.begin(), mixed.end());
        std::size_t const copied =
                fx.source->copyByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No).copied_count;

        REQUIRE(copied == 2);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).size() == 1);
    }

    SECTION("Copy — non-existent EntityIDs") {
        std::unordered_set<EntityId> const fake = {EntityId(99999), EntityId(88888)};
        std::size_t const copied =
                fx.source->copyByEntityIdsWithReceipt(*fx.target, fake, NotifyObservers::No).copied_count;

        REQUIRE(copied == 0);
        REQUIRE(fx.target->getTimesWithData().empty());
    }

    SECTION("Copy — empty EntityID set") {
        std::unordered_set<EntityId> const empty_set;
        std::size_t const copied =
                fx.source->copyByEntityIdsWithReceipt(*fx.target, empty_set, NotifyObservers::No).copied_count;

        REQUIRE(copied == 0);
        REQUIRE(fx.target->getTimesWithData().empty());
    }
}

// ============================================================================
// Move by EntityID
// ============================================================================
TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - Move by EntityID",
                   "[ragged][entity][move][integration]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    // Populate source: 2 items at t=10, 1 at t=20
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample2());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample3());

    SECTION("Basic move — single time") {
        auto ids_10_view = fx.source->getEntityIdsAtTime(ClockTicks{10});
        std::vector<EntityId> ids_10(ids_10_view.begin(), ids_10_view.end());
        REQUIRE(ids_10.size() == 2);

        std::unordered_set<EntityId> const id_set(ids_10.begin(), ids_10.end());
        std::size_t const moved =
                fx.source->moveByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No).moved_count;

        REQUIRE(moved == 2);

        // Source lost t=10 entries
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 0);
        REQUIRE(fx.source->getAtTime(ClockTicks{20}).size() == 1);

        // Target gained them
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).empty());

        // Target preserves original entity IDs
        auto target_ids = get_all_entity_ids(*fx.target);
        REQUIRE(target_ids == ids_10);
    }

    SECTION("Move — mixed times") {
        auto ids_10_view = fx.source->getEntityIdsAtTime(ClockTicks{10});
        auto ids_20_view = fx.source->getEntityIdsAtTime(ClockTicks{20});
        std::vector<EntityId> ids_10(ids_10_view.begin(), ids_10_view.end());
        std::vector<EntityId> ids_20(ids_20_view.begin(), ids_20_view.end());

        std::vector<EntityId> mixed = {ids_10[0], ids_20[0]};
        std::unordered_set<EntityId> const id_set(mixed.begin(), mixed.end());
        std::size_t const moved =
                fx.source->moveByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No).moved_count;

        REQUIRE(moved == 2);
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 1);// 1 remaining
        REQUIRE(fx.source->getAtTime(ClockTicks{20}).size() == 0);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).size() == 1);
    }

    SECTION("Move — non-existent EntityIDs") {
        std::unordered_set<EntityId> const fake = {EntityId(99999), EntityId(88888)};
        std::size_t const moved =
                fx.source->moveByEntityIdsWithReceipt(*fx.target, fake, NotifyObservers::No).moved_count;

        REQUIRE(moved == 0);
        REQUIRE(fx.target->getTimesWithData().empty());
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(fx.source->getAtTime(ClockTicks{20}).size() == 1);
    }
}

// ============================================================================
// Data integrity after copy / move
// ============================================================================
TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - Copy/Move preserves data integrity",
                   "[ragged][entity][integrity][integration]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample2());

    SECTION("Copy preserves element count and size") {
        auto ids = fx.source->getEntityIdsAtTime(ClockTicks{10});
        std::unordered_set<EntityId> const id_set(ids.begin(), ids.end());
        (void) fx.source->copyByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No);

        auto src_elems = fx.source->getAtTime(ClockTicks{10});
        auto tgt_elems = fx.target->getAtTime(ClockTicks{10});
        REQUIRE(src_elems.size() == tgt_elems.size());
    }

    SECTION("Move preserves element count and size") {
        auto ids_view = fx.source->getEntityIdsAtTime(ClockTicks{10});
        std::vector<EntityId> ids(ids_view.begin(), ids_view.end());

        // Snapshot original count
        auto original = fx.source->getAtTime(ClockTicks{10});
        auto original_count = original.size();

        std::unordered_set<EntityId> const id_set(ids.begin(), ids.end());
        (void) fx.source->moveByEntityIdsWithReceipt(*fx.target, id_set, NotifyObservers::No);

        auto tgt_elems = fx.target->getAtTime(ClockTicks{10});
        REQUIRE(tgt_elems.size() == original_count);
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 0);
    }
}

// ============================================================================
// Overwrite merge (mergeOverwriteTo)
// ============================================================================
TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - mergeOverwriteTo",
                   "[ragged][entity][merge][integration]",
                   LineData, MaskData, PointData) {

    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    SECTION("Overwrite existing time") {
        Traits::add(*fx.target, ClockTicks{10}, Traits::sample1());
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample2());
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample3());

        auto const source_ids = get_all_entity_ids(*fx.source);
        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE(merged.has_value());
        REQUIRE(*merged == 2);
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 2);
        REQUIRE(get_all_entity_ids(*fx.target) == source_ids);
    }

    SECTION("Add new time from source") {
        Traits::add(*fx.target, ClockTicks{10}, Traits::sample1());
        Traits::add(*fx.source, ClockTicks{30}, Traits::sample2());

        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE(merged.has_value());
        REQUIRE(*merged == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{30}).size() == 1);
    }

    SECTION("Mixed overwrite and add") {
        Traits::add(*fx.target, ClockTicks{10}, Traits::sample1());
        Traits::add(*fx.target, ClockTicks{20}, Traits::sample2());
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample3());
        Traits::add(*fx.source, ClockTicks{30}, Traits::sample1());

        auto const source_ids_10_view = fx.source->getEntityIdsAtTime(ClockTicks{10});
        std::vector<EntityId> const source_ids_10(source_ids_10_view.begin(),
                                                  source_ids_10_view.end());

        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE(merged.has_value());
        REQUIRE(*merged == 2);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).size() == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{30}).size() == 1);

        auto const target_ids_10_view = fx.target->getEntityIdsAtTime(ClockTicks{10});
        std::vector<EntityId> const target_ids_10(target_ids_10_view.begin(),
                                                  target_ids_10_view.end());
        REQUIRE(target_ids_10 == source_ids_10);
    }

    SECTION("Cross-time EntityId collision") {
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
        auto const source_ids = fx.source->getEntityIdsAtTime(ClockTicks{10});
        REQUIRE(source_ids.size() == 1);
        EntityId const shared_id = source_ids[0];

        fx.target->addEntryAtTime(
                TimeFrameIndex(3), Traits::sample2(), shared_id, NotifyObservers::No);

        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE(merged.has_value());
        REQUIRE(*merged == 1);
        REQUIRE(fx.target->getAtTime(ClockTicks{30}).empty());
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
        REQUIRE(get_all_entity_ids(*fx.target) == std::vector<EntityId>{shared_id});
    }

    SECTION("Empty source") {
        Traits::add(*fx.target, ClockTicks{10}, Traits::sample1());

        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE(merged.has_value());
        REQUIRE(*merged == 0);
        REQUIRE(fx.target->getAtTime(ClockTicks{10}).size() == 1);
    }

    SECTION("TimeFrame mismatch") {
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
        Traits::add(*fx.target, ClockTicks{20}, Traits::sample2());

        auto const different_time_frame =
                std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
        fx.target->setTimeFrame(different_time_frame);

        auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);

        REQUIRE_FALSE(merged.has_value());
        REQUIRE(fx.target->getAtTime(ClockTicks{20}).size() == 1);
        REQUIRE(fx.source->getAtTime(ClockTicks{10}).size() == 1);
    }

    SECTION("Self-merge rejected") {
        Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());

        auto const merged = fx.source->mergeOverwriteTo(*fx.source, NotifyObservers::No);

        REQUIRE_FALSE(merged.has_value());
    }
}

TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - clearByEntityIdsWithReceipt and clearAtTimeWithReceipt",
                   "[ragged][entity][lineage][integration]",
                   LineData, MaskData, PointData) {
    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample2());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample3());
    Traits::add(*fx.source, ClockTicks{30}, Traits::sample1());

    auto const initial_ids = get_all_entity_ids(*fx.source);
    REQUIRE(initial_ids.size() == 4U);

    // No-op clearByEntityIdsWithReceipt allocates zero survivor bytes
    auto const noop_by_id =
            fx.source->clearByEntityIdsWithReceipt({EntityId{999999U}}, NotifyObservers::No);
    CHECK_FALSE(static_cast<bool>(noop_by_id));
    CHECK(noop_by_id.survivors.allocatedBytes() == 0U);

    // Clear flat index 2 (second entry at t=2) -> survivors map dst {0,1,2} -> src {0,1,3}
    auto const by_id =
            fx.source->clearByEntityIdsWithReceipt({initial_ids[2]}, NotifyObservers::No);
    REQUIRE(static_cast<bool>(by_id));
    CHECK(by_id.removed_count == 1U);
    CHECK(by_id.survivors.sourceCount() == 4U);
    CHECK(by_id.survivors.survivorCount() == 3U);
    CHECK(by_id.survivors.mapDstToSrc(0U) == 0U);
    CHECK(by_id.survivors.mapDstToSrc(1U) == 1U);
    CHECK(by_id.survivors.mapDstToSrc(2U) == 3U);

    // Empty-frame clearAtTimeWithReceipt is a zero-allocation no-op
    auto const tf = fx.dm->getTime(TimeKey("test_time"));
    auto const noop_at_time = fx.source->clearAtTimeWithReceipt(
            tf->getTimeAtIndex(TimeFrameIndex(0)), NotifyObservers::No);
    CHECK_FALSE(static_cast<bool>(noop_at_time));
    CHECK(noop_at_time.survivors.allocatedBytes() == 0U);

    // Clear t=2 (currently flat index 1 out of 3) -> survivors map dst {0,1} -> src {0,2}
    auto const at_time = fx.source->clearAtTimeWithReceipt(
            tf->getTimeAtIndex(TimeFrameIndex(2)), NotifyObservers::No);
    REQUIRE(static_cast<bool>(at_time));
    CHECK(at_time.removed_count == 1U);
    CHECK(at_time.survivors.sourceCount() == 3U);
    CHECK(at_time.survivors.survivorCount() == 2U);
    CHECK(at_time.survivors.mapDstToSrc(0U) == 0U);
    CHECK(at_time.survivors.mapDstToSrc(1U) == 2U);
    CHECK(get_all_entity_ids(*fx.source) == std::vector<EntityId>{initial_ids[0], initial_ids[3]});
}

TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - moveByEntityIdsWithReceipt and moveByEntityIdsAtTimesWithReceipt",
                   "[ragged][entity][lineage][integration]",
                   LineData, MaskData, PointData) {
    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    // Source: idx 1 (tick 10, s0), idx 2 (tick 20, s1), idx 3 (tick 30, s2)
    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample2());
    Traits::add(*fx.source, ClockTicks{30}, Traits::sample3());
    // Target: out-of-order frames idx 2 (tick 20, d0) then idx 1 (tick 10, d1)
    Traits::add(*fx.target, ClockTicks{20}, Traits::sample1());
    Traits::add(*fx.target, ClockTicks{10}, Traits::sample2());

    auto const src_ids = get_all_entity_ids(*fx.source);
    auto const dst_ids = get_all_entity_ids(*fx.target);
    REQUIRE(src_ids.size() == 3U);
    REQUIRE(dst_ids.size() == 2U);

    // Move s0 (t=1, appends after d1 at cut 2) and s2 (t=3, brand-new frame appended at back cut 2)
    std::unordered_set<EntityId> moved_ids;
    auto const tr = fx.source->moveByEntityIdsWithReceipt(
            *fx.target, {src_ids[0], src_ids[2]}, NotifyObservers::No, &moved_ids);
    REQUIRE(static_cast<bool>(tr));
    CHECK(tr.moved_count == 2U);
    CHECK(moved_ids == std::unordered_set<EntityId>{src_ids[0], src_ids[2]});
    CHECK(tr.src_survivors.mapDstToSrc(0U) == 1U);

    std::vector<std::size_t> scratch;
    tr.dst_retained.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    tr.dst_retained.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
    tr.dst_from_src.mapDstToSrc(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    tr.dst_from_src.mapDstToSrc(3U, scratch);
    CHECK(scratch == std::vector<std::size_t>{2U});
}

TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - copyByEntityIdsWithReceipt from View and self-copy",
                   "[ragged][entity][lineage][integration]",
                   LineData, MaskData, PointData) {
    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;

    Traits::add(*fx.source, ClockTicks{10}, Traits::sample1());
    Traits::add(*fx.source, ClockTicks{20}, Traits::sample2());
    Traits::add(*fx.target, ClockTicks{20}, Traits::sample3());

    auto const src_ids = get_all_entity_ids(*fx.source);
    REQUIRE(src_ids.size() == 2U);

    // 1. Copy from CoW View source into target without materializing view
    auto view_src = TestType::createView(fx.source, TimeFrameIndex(2), TimeFrameIndex(3));
    REQUIRE(view_src->isView());
    REQUIRE(view_src->getTotalEntryCount() == 1U);
    std::unordered_set<EntityId> minted;
    auto const cr = view_src->copyByEntityIdsWithReceipt(
            *fx.target, {src_ids[1]}, NotifyObservers::No, &minted);
    REQUIRE(static_cast<bool>(cr));
    CHECK(cr.copied_count == 1U);
    CHECK(minted.size() == 1U);

    std::vector<std::size_t> scratch;
    cr.dst_retained_or_absorbed.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    cr.dst_from_src.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});

    // 2. Self-copy on fx.source duplicates src 0 at t=1 (inserted at cut 1 before t=2)
    auto const self_cr = fx.source->copyByEntityIdsWithReceipt(
            *fx.source, {src_ids[0]}, NotifyObservers::No);
    REQUIRE(static_cast<bool>(self_cr));
    auto const self_map = self_cr.toSelfCopyRunMap();
    self_map.mapDstToSrc(0U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    self_map.mapDstToSrc(1U, scratch);
    CHECK(scratch == std::vector<std::size_t>{0U});
    self_map.mapDstToSrc(2U, scratch);
    CHECK(scratch == std::vector<std::size_t>{1U});
}

TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - copyByEntityIdsWithReceipt and moveByEntityIdsWithReceipt convert clocks internally",
                   "[ragged][entity][lineage][clock_ticks][integration]",
                   LineData, MaskData, PointData) {
    using Traits = RaggedTestTraits<TestType>;
    DataManager dm;
    dm.setTime(TimeKey("fast"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40}));
    dm.setTime(TimeKey("slow"), std::make_shared<TimeFrame>(std::vector<int>{0, 20, 40}));

    dm.setData<TestType>("src", TimeKey("fast"));
    dm.setData<TestType>("dst_copy", TimeKey("slow"));
    dm.setData<TestType>("dst_move", TimeKey("slow"));

    auto src = dm.getData<TestType>("src");
    auto dst_copy = dm.getData<TestType>("dst_copy");
    auto dst_move = dm.getData<TestType>("dst_move");
    REQUIRE(src != nullptr);
    REQUIRE(dst_copy != nullptr);
    REQUIRE(dst_move != nullptr);

    // Insert at fast index 2 (ClockTicks{20}) and fast index 4 (ClockTicks{40})
    Traits::add(*src, ClockTicks{20}, Traits::sample1());
    Traits::add(*src, ClockTicks{40}, Traits::sample2());

    auto const src_ids = get_all_entity_ids(*src);
    REQUIRE(src_ids.size() == 2U);

    // Copy converts internally using src->_time_frame and dst_copy->_time_frame
    std::unordered_set<EntityId> minted;
    auto const copy_rcpt = src->copyByEntityIdsWithReceipt(
            *dst_copy, {src_ids[0]}, NotifyObservers::No, &minted);
    REQUIRE(static_cast<bool>(copy_rcpt));
    CHECK(copy_rcpt.copied_count == 1U);
    CHECK(minted.size() == 1U);
    CHECK(dst_copy->getAtTime(ClockTicks{20}, ClockLookupMode::Exact).size() == 1U);
    CHECK(dst_copy->getAtTime(ClockTicks{40}, ClockLookupMode::Exact).empty());

    // Move converts internally and captures exact original source index for undo
    std::unordered_set<EntityId> moved;
    std::unordered_map<EntityId, TimeFrameIndex> orig_src_times;
    auto const move_rcpt = src->moveByEntityIdsWithReceipt(
            *dst_move, {src_ids[0], src_ids[1]}, NotifyObservers::No, &moved, &orig_src_times);
    REQUIRE(static_cast<bool>(move_rcpt));
    CHECK(move_rcpt.moved_count == 2U);
    CHECK(moved.size() == 2U);
    CHECK(src->getTotalEntryCount() == 0U);
    CHECK(dst_move->getAtTime(ClockTicks{20}, ClockLookupMode::Exact).size() == 1U);
    CHECK(dst_move->getAtTime(ClockTicks{40}, ClockLookupMode::Exact).size() == 1U);
    REQUIRE(orig_src_times.size() == 2U);
    CHECK(orig_src_times.at(src_ids[0]) == TimeFrameIndex(2));
    CHECK(orig_src_times.at(src_ids[1]) == TimeFrameIndex(4));
}

TEMPLATE_TEST_CASE("RaggedTimeSeries+DM - In-place element mutations bump EntitySlot edit_version",
                   "[ragged][entity][version][integration]",
                   LineData, MaskData, PointData) {
    using Traits = RaggedTestTraits<TestType>;
    EntityTestFixture<TestType> const fx;
    EntityRegistry * const reg = fx.dm->getEntityRegistry();
    REQUIRE(reg != nullptr);

    fx.source->setImageSize(ImageSize{100, 100});
    fx.target->setImageSize(ImageSize{100, 100});

    EntityId const e0 = fx.source->addAtTime(ClockTicks{10}, Traits::sample1(), NotifyObservers::No);
    EntityId const e1 = fx.source->addAtTime(ClockTicks{20}, Traits::sample2(), NotifyObservers::No);
    EntityId const t_keep =
            fx.target->addAtTime(ClockTicks{0}, Traits::sample3(), NotifyObservers::No);
    EntityId const t_overwritten =
            fx.target->addAtTime(ClockTicks{20}, Traits::sample1(), NotifyObservers::No);

    std::array<EntityId, 4> const tracked{e0, e1, t_keep, t_overwritten};
    std::array<std::uint32_t, 4> versions{};
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{1U, 1U, 1U, 1U});

    // 1. getMutableData bumps only the mutated element's edit_version
    {
        auto mod = fx.source->getMutableData(e0, NotifyObservers::No);
        REQUIRE(mod.has_value());
        mod->get() = Traits::sample3();
    }
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{2U, 1U, 1U, 1U});

    // 2. changeImageSize rescales all resident elements in place and bumps their edit_versions
    fx.source->changeImageSize(ImageSize{100, 100});// same size -> no-op
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{2U, 1U, 1U, 1U});

    fx.source->changeImageSize(ImageSize{200, 200});
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{3U, 2U, 1U, 1U});

    // 3. mergeOverwriteTo: cross-time colliding e0 bumps (3 -> 4), untouched t_keep stays 1,
    //    and overwritten t_overwritten at t=20 is tombstoned (1 -> 0).
    fx.target->addEntryAtTime(TimeFrameIndex(3), Traits::sample2(), e0, NotifyObservers::No);
    auto const merged = fx.source->mergeOverwriteTo(*fx.target, NotifyObservers::No);
    REQUIRE(merged.has_value());
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{4U, 2U, 1U, 0U});

    // 4. moveByEntityIdsAtTimesWithReceipt bumps edit_version when timestamp shifts, not on same-tick transfer
    std::unordered_map<EntityId, TimeFrameIndex> const shifted_times{
            {e1, TimeFrameIndex(3)},     // shifted from t=20 (idx 2) -> t=30 (idx 3)
            {t_keep, TimeFrameIndex(0)}};// unchanged at t=0 (idx 0)
    auto const tr = fx.target->moveByEntityIdsAtTimesWithReceipt(
            *fx.source, shifted_times, NotifyObservers::No);
    REQUIRE(tr.moved_count == 2U);
    reg->resolveBatchEditVersions(tracked, versions);
    CHECK(versions == std::array<std::uint32_t, 4>{4U, 3U, 1U, 0U});

    // Owner-scoped query on target evicts moved e1 and t_keep to 0 while keeping e0 live in target
    reg->resolveBatchEditVersions(tracked, versions, fx.target->containerId());
    CHECK(versions == std::array<std::uint32_t, 4>{4U, 0U, 0U, 0U});
}

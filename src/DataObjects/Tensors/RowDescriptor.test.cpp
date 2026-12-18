/**
 * @file RowDescriptor.test.cpp
 * @brief Unit tests for RowDescriptor
 *
 * Tests the tensor row descriptor, including:
 * - Factory construction (ordinal, time indices, intervals)
 * - Row count queries
 * - Type-specific access and error handling
 * - Row labeling
 * - Equality comparison
 * - Edge cases
 */

#include <catch2/catch_test_macros.hpp>

#include "Tensors/RowDescriptor.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <memory>
#include <variant>
#include <vector>

// =============================================================================
// Helper: create a simple TimeFrame for testing
// =============================================================================

static std::shared_ptr<TimeFrame> makeTestTimeFrame(std::size_t size) {
    std::vector<int> times(size);
    for (std::size_t i = 0; i < size; ++i) {
        times[i] = static_cast<int>(i);
    }
    return std::make_shared<TimeFrame>(times);
}

// =============================================================================
// Ordinal Row Tests
// =============================================================================

TEST_CASE("RowDescriptor ordinal construction", "[RowDescriptor]") {
    auto rd = RowDescriptor::ordinal(50);

    CHECK(rd.type() == RowType::Ordinal);
    CHECK(rd.count() == 50);
    CHECK(rd.timeFrame() == nullptr);
}

TEST_CASE("RowDescriptor ordinal zero rows", "[RowDescriptor]") {
    auto rd = RowDescriptor::ordinal(0);

    CHECK(rd.type() == RowType::Ordinal);
    CHECK(rd.count() == 0);
}

TEST_CASE("RowDescriptor ordinal labels", "[RowDescriptor]") {
    auto rd = RowDescriptor::ordinal(3);

    auto label0 = rd.labelAt(0);
    auto label1 = rd.labelAt(1);
    auto label2 = rd.labelAt(2);

    CHECK(std::holds_alternative<std::size_t>(label0));
    CHECK(std::get<std::size_t>(label0) == 0);
    CHECK(std::get<std::size_t>(label1) == 1);
    CHECK(std::get<std::size_t>(label2) == 2);

    CHECK_THROWS_AS(rd.labelAt(3), std::out_of_range);
}

TEST_CASE("RowDescriptor ordinal rejects time-specific access", "[RowDescriptor]") {
    auto rd = RowDescriptor::ordinal(10);

    CHECK_THROWS_AS(rd.timeStorage(), std::logic_error);
    CHECK_THROWS_AS(rd.timeStoragePtr(), std::logic_error);
    CHECK_THROWS_AS(rd.intervals(), std::logic_error);
}

// =============================================================================
// TimeFrameIndex Row Tests
// =============================================================================

TEST_CASE("RowDescriptor fromTimeIndices construction", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(1000);
    auto storage = TimeIndexStorageFactory::createDense(TimeFrameIndex{100}, 50);

    auto rd = RowDescriptor::fromTimeIndices(storage, tf);

    CHECK(rd.type() == RowType::TimeFrameIndex);
    CHECK(rd.count() == 50);
    CHECK(rd.timeFrame() == tf);
}

TEST_CASE("RowDescriptor fromTimeIndices time storage access", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto storage = TimeIndexStorageFactory::createDense(TimeFrameIndex{0}, 10);

    auto rd = RowDescriptor::fromTimeIndices(storage, tf);

    auto const & ts = rd.timeStorage();
    CHECK(ts.size() == 10);
    CHECK(ts.getTimeFrameIndexAt(0) == TimeFrameIndex{0});
    CHECK(ts.getTimeFrameIndexAt(9) == TimeFrameIndex{9});

    // shared_ptr access
    auto ptr = rd.timeStoragePtr();
    CHECK(ptr != nullptr);
    CHECK(ptr->size() == 10);
}

TEST_CASE("RowDescriptor fromTimeIndices labels", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto storage = TimeIndexStorageFactory::createDense(TimeFrameIndex{10}, 5);

    auto rd = RowDescriptor::fromTimeIndices(storage, tf);

    auto label0 = rd.labelAt(0);
    auto label2 = rd.labelAt(2);

    CHECK(std::holds_alternative<TimeFrameIndex>(label0));
    CHECK(std::get<TimeFrameIndex>(label0) == TimeFrameIndex{10});
    CHECK(std::get<TimeFrameIndex>(label2) == TimeFrameIndex{12});

    CHECK_THROWS_AS(rd.labelAt(5), std::out_of_range);
}

TEST_CASE("RowDescriptor fromTimeIndices with sparse storage", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(1000);
    auto storage = TimeIndexStorageFactory::createFromTimeIndices({TimeFrameIndex{5}, TimeFrameIndex{20}, TimeFrameIndex{100}});

    auto rd = RowDescriptor::fromTimeIndices(storage, tf);

    CHECK(rd.count() == 3);
    CHECK(std::get<TimeFrameIndex>(rd.labelAt(0)) == TimeFrameIndex{5});
    CHECK(std::get<TimeFrameIndex>(rd.labelAt(1)) == TimeFrameIndex{20});
    CHECK(std::get<TimeFrameIndex>(rd.labelAt(2)) == TimeFrameIndex{100});
}

TEST_CASE("RowDescriptor fromTimeIndices null arguments", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto storage = TimeIndexStorageFactory::createDenseFromZero(10);

    CHECK_THROWS_AS(
            RowDescriptor::fromTimeIndices(nullptr, tf),
            std::invalid_argument);

    // nullptr TimeFrame is allowed — DataManager assigns it later
    auto rd = RowDescriptor::fromTimeIndices(storage, nullptr);
    CHECK(rd.type() == RowType::TimeFrameIndex);
    CHECK(rd.count() == 10);
    CHECK(rd.timeFrame() == nullptr);
}

TEST_CASE("RowDescriptor fromTimeIndices rejects interval access", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto storage = TimeIndexStorageFactory::createDenseFromZero(10);

    auto rd = RowDescriptor::fromTimeIndices(storage, tf);
    CHECK_THROWS_AS(rd.intervals(), std::logic_error);
}

// =============================================================================
// Interval Row Tests
// =============================================================================

TEST_CASE("RowDescriptor fromIntervals construction", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(1000);
    std::vector<TimeFrameInterval> const intervals{
            {TimeFrameIndex{0}, TimeFrameIndex{99}},
            {TimeFrameIndex{100}, TimeFrameIndex{199}},
            {TimeFrameIndex{200}, TimeFrameIndex{299}}};

    auto rd = RowDescriptor::fromIntervals(intervals, tf);

    CHECK(rd.type() == RowType::Interval);
    CHECK(rd.count() == 3);
    CHECK(rd.timeFrame() == tf);
}

TEST_CASE("RowDescriptor fromIntervals access", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(1000);
    std::vector<TimeFrameInterval> const intervals{
            {TimeFrameIndex{0}, TimeFrameIndex{49}},
            {TimeFrameIndex{50}, TimeFrameIndex{99}}};

    auto rd = RowDescriptor::fromIntervals(intervals, tf);

    auto span = rd.intervals();
    REQUIRE(span.size() == 2);
    CHECK(span[0].start == TimeFrameIndex{0});
    CHECK(span[0].end == TimeFrameIndex{49});
    CHECK(span[1].start == TimeFrameIndex{50});
    CHECK(span[1].end == TimeFrameIndex{99});
}

TEST_CASE("RowDescriptor fromIntervals labels", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(1000);
    std::vector<TimeFrameInterval> const intervals{
            {TimeFrameIndex{10}, TimeFrameIndex{20}},
            {TimeFrameIndex{30}, TimeFrameIndex{40}}};

    auto rd = RowDescriptor::fromIntervals(intervals, tf);

    auto label0 = rd.labelAt(0);
    CHECK(std::holds_alternative<TimeFrameInterval>(label0));
    auto interval = std::get<TimeFrameInterval>(label0);
    CHECK(interval.start == TimeFrameIndex{10});
    CHECK(interval.end == TimeFrameIndex{20});

    CHECK_THROWS_AS(rd.labelAt(2), std::out_of_range);
}

TEST_CASE("RowDescriptor fromIntervals empty", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto rd = RowDescriptor::fromIntervals({}, tf);

    CHECK(rd.count() == 0);
    CHECK(rd.intervals().empty());
}

TEST_CASE("RowDescriptor fromIntervals null time_frame", "[RowDescriptor]") {
    // nullptr TimeFrame is allowed — DataManager assigns it later
    auto rd = RowDescriptor::fromIntervals(
            {{TimeFrameIndex{0}, TimeFrameIndex{10}}}, nullptr);
    CHECK(rd.type() == RowType::Interval);
    CHECK(rd.count() == 1);
    CHECK(rd.timeFrame() == nullptr);
}

TEST_CASE("RowDescriptor fromIntervals rejects time storage access", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto rd = RowDescriptor::fromIntervals(
            {{TimeFrameIndex{0}, TimeFrameIndex{10}}}, tf);

    CHECK_THROWS_AS(rd.timeStorage(), std::logic_error);
    CHECK_THROWS_AS(rd.timeStoragePtr(), std::logic_error);
}

// =============================================================================
// Equality Tests
// =============================================================================

TEST_CASE("RowDescriptor ordinal equality", "[RowDescriptor]") {
    auto a = RowDescriptor::ordinal(10);
    auto b = RowDescriptor::ordinal(10);
    auto c = RowDescriptor::ordinal(20);

    CHECK(a == b);
    CHECK(a != c);
}

TEST_CASE("RowDescriptor different types are not equal", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto ordinal = RowDescriptor::ordinal(10);
    auto time_based = RowDescriptor::fromTimeIndices(
            TimeIndexStorageFactory::createDenseFromZero(10), tf);

    CHECK(ordinal != time_based);
}

TEST_CASE("RowDescriptor time index equality", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    auto a = RowDescriptor::fromTimeIndices(
            TimeIndexStorageFactory::createDense(TimeFrameIndex{0}, 10), tf);
    auto b = RowDescriptor::fromTimeIndices(
            TimeIndexStorageFactory::createDense(TimeFrameIndex{0}, 10), tf);
    auto c = RowDescriptor::fromTimeIndices(
            TimeIndexStorageFactory::createDense(TimeFrameIndex{5}, 10), tf);

    CHECK(a == b);
    CHECK(a != c);
}

TEST_CASE("RowDescriptor interval equality", "[RowDescriptor]") {
    auto tf = makeTestTimeFrame(100);
    std::vector<TimeFrameInterval> const intervals1{
            {TimeFrameIndex{0}, TimeFrameIndex{10}}};
    std::vector<TimeFrameInterval> const intervals2{
            {TimeFrameIndex{0}, TimeFrameIndex{10}}};
    std::vector<TimeFrameInterval> const intervals3{
            {TimeFrameIndex{0}, TimeFrameIndex{20}}};

    auto a = RowDescriptor::fromIntervals(intervals1, tf);
    auto b = RowDescriptor::fromIntervals(intervals2, tf);
    auto c = RowDescriptor::fromIntervals(intervals3, tf);

    CHECK(a == b);
    CHECK(a != c);
}

// =============================================================================
// EntityId Row Tests & String Round-Trip
// =============================================================================

namespace {

consteval bool verifyRowTypeStringRoundTrip() {
    for (RowType const rt: kAllRowTypes) {
        auto const parsed = rowTypeFromString(rowTypeToString(rt));
        if (!parsed.has_value() || *parsed != rt) {
            return false;
        }
    }
    return !rowTypeFromString("NotARowType").has_value();
}
static_assert(verifyRowTypeStringRoundTrip(), "RowType <-> string round-trip must hold for all RowTypes");

}// namespace

TEST_CASE("RowDescriptor fromEntityIds construction, labels, CoW mutation, and filterRows", "[RowDescriptor][EntityId]") {
    auto tf = makeTestTimeFrame(100);
    std::vector<EntityId> const ids{EntityId{101}, EntityId{202}, EntityId{303}, EntityId{404}};
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(ids);

    CHECK_THROWS_AS(RowDescriptor::fromEntityIds(std::shared_ptr<std::vector<EntityId> const>{}, tf),
                    std::invalid_argument);

    auto rd = RowDescriptor::fromEntityIds(shared_ids, tf);
    CHECK(rd.type() == RowType::EntityId);
    CHECK(rd.count() == 4);
    CHECK(rd.timeFrame() == tf);
    CHECK(rd.entityIdsPtr().get() == shared_ids.get());
    CHECK_THROWS_AS(rd.timeStorage(), std::logic_error);
    CHECK_THROWS_AS(rd.intervals(), std::logic_error);

    auto span = rd.entityIds();
    REQUIRE(span.size() == 4);
    CHECK(span[0] == EntityId{101});
    CHECK(span[3] == EntityId{404});

    auto const lbl1 = rd.labelAt(1);
    REQUIRE(std::holds_alternative<EntityId>(lbl1));
    CHECK(std::get<EntityId>(lbl1) == EntityId{202});
    CHECK_THROWS_AS(rd.labelAt(4), std::out_of_range);

    // Equality: fast pointer check + value comparison
    auto rd_same_ptr = RowDescriptor::fromEntityIds(shared_ids, nullptr);
    auto rd_same_vals = RowDescriptor::fromEntityIds(ids, nullptr);
    auto rd_diff_vals = RowDescriptor::fromEntityIds(
            std::vector<EntityId>{EntityId{101}, EntityId{999}, EntityId{303}, EntityId{404}});
    CHECK(rd == rd_same_ptr);
    CHECK(rd == rd_same_vals);
    CHECK(rd != rd_diff_vals);
    CHECK(rd != RowDescriptor::ordinal(4));

    // filterRows identity fast-path shares entityIdsPtr() zero-copy
    std::vector<std::size_t> const identity_idx{0, 1, 2, 3};
    auto const filtered_id = rd.filterRows(identity_idx);
    CHECK(filtered_id.entityIdsPtr().get() == shared_ids.get());

    // filterRows subset produces exact surviving EntityIds
    std::vector<std::size_t> const subset_idx{0, 2, 3};
    auto const filtered_sub = rd.filterRows(subset_idx);
    REQUIRE(filtered_sub.type() == RowType::EntityId);
    REQUIRE(filtered_sub.count() == 3);
    CHECK(filtered_sub.entityIds()[0] == EntityId{101});
    CHECK(filtered_sub.entityIds()[1] == EntityId{303});
    CHECK(filtered_sub.entityIds()[2] == EntityId{404});

    // Copy-on-Write appendEntityId and insertEntityId leave shared snapshot untouched
    RowDescriptor const snapshot = rd;
    rd.appendEntityId(EntityId{505});
    rd.insertEntityId(1, EntityId{150});

    CHECK(snapshot.count() == 4);
    CHECK(snapshot.entityIdsPtr().get() == shared_ids.get());
    CHECK(snapshot.entityIds()[1] == EntityId{202});

    REQUIRE(rd.count() == 6);
    CHECK(rd.entityIds()[0] == EntityId{101});
    CHECK(rd.entityIds()[1] == EntityId{150});
    CHECK(rd.entityIds()[2] == EntityId{202});
    CHECK(rd.entityIds()[5] == EntityId{505});
}

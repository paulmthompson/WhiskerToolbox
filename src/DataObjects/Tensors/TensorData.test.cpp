/**
 * @file TensorData.test.cpp
 * @brief Unit tests for the refactored TensorData public API
 *
 * Tests cover:
 * - Default construction (empty tensor)
 * - Factory method: createTimeSeries2D
 * - Factory method: createFromIntervals
 * - Factory method: createND (2D, 3D, 4D)
 * - Factory method: createFromArmadillo (matrix and cube)
 * - Factory method: createOrdinal2D
 * - Dimension queries (ndim, shape, dimensions)
 * - Row queries (rowType, numRows)
 * - Column access (by index, by name)
 * - Element access (at, row, flatData, materializeFlat)
 * - Named columns
 * - Backend conversion (toArmadillo, asArmadilloMatrix, asArmadilloCube)
 * - Materialization
 * - Mutation (setData)
 * - Storage access, isEmpty, isContiguous
 * - TimeFrame management
 * - Copy and move semantics
 * - Observer notification
 * - DataTraits
 * - Error handling / edge cases
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Tensors/TensorData.hpp"

#include "Tensors/storage/ArmadilloTensorStorage.hpp"
#include "Tensors/storage/DenseTensorStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <armadillo>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

// =============================================================================
// Helpers
// =============================================================================

namespace {

/// Create a simple dense TimeIndexStorage from 0..count-1
std::shared_ptr<TimeIndexStorage> makeDenseTimeStorage(std::size_t count) {
    return TimeIndexStorageFactory::createDenseFromZero(count);
}

/// Create a simple TimeFrame
std::shared_ptr<TimeFrame> makeTimeFrame(std::size_t size) {
    std::vector<int> timestamps(size);
    for (std::size_t i = 0; i < size; ++i) {
        timestamps[i] = static_cast<int>(i);
    }
    return std::make_shared<TimeFrame>(timestamps);
}

}// anonymous namespace

// =============================================================================
// Default Construction
// =============================================================================

TEST_CASE("TensorData default construction is empty", "[TensorData]") {
    TensorData const tensor;

    CHECK(tensor.isEmpty());
    CHECK(tensor.ndim() == 0);
    CHECK(tensor.shape().empty());
    CHECK(tensor.numRows() == 0);
    CHECK(tensor.rowType() == RowType::Ordinal);
    CHECK_FALSE(tensor.hasNamedColumns());
    CHECK_FALSE(tensor.isContiguous());
    CHECK(tensor.getTimeFrame() == nullptr);
}

// =============================================================================
// createTimeSeries2D
// =============================================================================

TEST_CASE("TensorData createTimeSeries2D basic", "[TensorData]") {
    // 3 rows × 4 columns
    std::vector<float> const data = {
            1.0f, 2.0f, 3.0f, 4.0f,
            5.0f, 6.0f, 7.0f, 8.0f,
            9.0f, 10.0f, 11.0f, 12.0f};
    auto ts = makeDenseTimeStorage(3);
    auto tf = makeTimeFrame(100);

    auto tensor = TensorData::createTimeSeries2D(
            data, 3, 4, ts, tf, {"a", "b", "c", "d"});

    CHECK_FALSE(tensor.isEmpty());
    CHECK(tensor.ndim() == 2);
    CHECK(tensor.shape() == std::vector<std::size_t>{3, 4});
    CHECK(tensor.numRows() == 3);
    CHECK(tensor.rowType() == RowType::TimeFrameIndex);
    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.columnNames() == std::vector<std::string>{"a", "b", "c", "d"});
    CHECK(tensor.numColumns() == 4);
    CHECK(tensor.isContiguous());
    CHECK(tensor.getTimeFrame() == tf);
}

TEST_CASE("TensorData createTimeSeries2D column access by index", "[TensorData]") {
    std::vector<float> const data = {
            1.0f, 2.0f,
            3.0f, 4.0f,
            5.0f, 6.0f};
    auto ts = makeDenseTimeStorage(3);
    auto tf = makeTimeFrame(100);

    auto tensor = TensorData::createTimeSeries2D(data, 3, 2, ts, tf);

    auto col0 = tensor.getColumn(0);
    REQUIRE(col0.size() == 3);
    CHECK_THAT(col0[0], WithinAbs(1.0f, 1e-5));
    CHECK_THAT(col0[1], WithinAbs(3.0f, 1e-5));
    CHECK_THAT(col0[2], WithinAbs(5.0f, 1e-5));

    auto col1 = tensor.getColumn(1);
    REQUIRE(col1.size() == 3);
    CHECK_THAT(col1[0], WithinAbs(2.0f, 1e-5));
    CHECK_THAT(col1[1], WithinAbs(4.0f, 1e-5));
    CHECK_THAT(col1[2], WithinAbs(6.0f, 1e-5));
}

TEST_CASE("TensorData createTimeSeries2D column access by name", "[TensorData]") {
    std::vector<float> const data = {
            10.0f, 20.0f,
            30.0f, 40.0f};
    auto ts = makeDenseTimeStorage(2);
    auto tf = makeTimeFrame(100);

    auto tensor = TensorData::createTimeSeries2D(
            data, 2, 2, ts, tf, {"alpha", "beta"});

    auto alpha = tensor.getColumn("alpha");
    REQUIRE(alpha.size() == 2);
    CHECK_THAT(alpha[0], WithinAbs(10.0f, 1e-5));
    CHECK_THAT(alpha[1], WithinAbs(30.0f, 1e-5));

    auto beta = tensor.getColumn("beta");
    REQUIRE(beta.size() == 2);
    CHECK_THAT(beta[0], WithinAbs(20.0f, 1e-5));
    CHECK_THAT(beta[1], WithinAbs(40.0f, 1e-5));
}

TEST_CASE("TensorData createTimeSeries2D element access", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    auto ts = makeDenseTimeStorage(2);
    auto tf = makeTimeFrame(100);

    auto tensor = TensorData::createTimeSeries2D(data, 2, 3, ts, tf);

    // at()
    std::vector<std::size_t> idx = {0, 0};
    CHECK_THAT(tensor.at(idx), WithinAbs(1.0f, 1e-5));
    idx = {0, 2};
    CHECK_THAT(tensor.at(idx), WithinAbs(3.0f, 1e-5));
    idx = {1, 0};
    CHECK_THAT(tensor.at(idx), WithinAbs(4.0f, 1e-5));
    idx = {1, 2};
    CHECK_THAT(tensor.at(idx), WithinAbs(6.0f, 1e-5));
}

TEST_CASE("TensorData createTimeSeries2D row access", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    auto ts = makeDenseTimeStorage(2);
    auto tf = makeTimeFrame(100);

    auto tensor = TensorData::createTimeSeries2D(data, 2, 3, ts, tf);

    auto row0 = tensor.row(0);
    REQUIRE(row0.size() == 3);
    CHECK_THAT(row0[0], WithinAbs(1.0f, 1e-5));
    CHECK_THAT(row0[1], WithinAbs(2.0f, 1e-5));
    CHECK_THAT(row0[2], WithinAbs(3.0f, 1e-5));

    auto row1 = tensor.row(1);
    REQUIRE(row1.size() == 3);
    CHECK_THAT(row1[0], WithinAbs(4.0f, 1e-5));
    CHECK_THAT(row1[1], WithinAbs(5.0f, 1e-5));
    CHECK_THAT(row1[2], WithinAbs(6.0f, 1e-5));
}

TEST_CASE("TensorData createTimeSeries2D error: null time_storage", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f};
    auto tf = makeTimeFrame(100);
    CHECK_THROWS_AS(
            TensorData::createTimeSeries2D(data, 1, 2, nullptr, tf),
            std::invalid_argument);
}

TEST_CASE("TensorData createTimeSeries2D accepts null time_frame", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f};
    auto ts = makeDenseTimeStorage(1);
    auto tensor = TensorData::createTimeSeries2D(data, 1, 2, ts, nullptr);
    CHECK(tensor.rowType() == RowType::TimeFrameIndex);
    CHECK(tensor.getTimeFrame() == nullptr);
}

TEST_CASE("TensorData createTimeSeries2D error: time_storage size mismatch", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto ts = makeDenseTimeStorage(3);// 3 != 2
    auto tf = makeTimeFrame(100);
    CHECK_THROWS_AS(
            TensorData::createTimeSeries2D(data, 2, 2, ts, tf),
            std::invalid_argument);
}

// =============================================================================
// createFromIntervals
// =============================================================================

TEST_CASE("TensorData createFromIntervals basic", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto tf = makeTimeFrame(100);
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{10}},
            {TimeFrameIndex{20}, TimeFrameIndex{30}}};

    auto tensor = TensorData::createFromIntervals(
            data, 2, 2, intervals, tf, {"metric_a", "metric_b"});

    CHECK(tensor.ndim() == 2);
    CHECK(tensor.numRows() == 2);
    CHECK(tensor.rowType() == RowType::Interval);
    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.getTimeFrame() == tf);
}

TEST_CASE("TensorData createFromIntervals error: intervals size mismatch", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto tf = makeTimeFrame(100);
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{10}}};// 1 interval but num_rows=2
    CHECK_THROWS_AS(
            TensorData::createFromIntervals(data, 2, 2, intervals, tf),
            std::invalid_argument);
}

// =============================================================================
// createND
// =============================================================================

TEST_CASE("TensorData createND 2D", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    auto tensor = TensorData::createND(data, {{"rows", 2}, {"cols", 3}});

    CHECK(tensor.ndim() == 2);
    CHECK(tensor.shape() == std::vector<std::size_t>{2, 3});
    CHECK(tensor.numRows() == 2);
    CHECK(tensor.rowType() == RowType::Ordinal);
    // Should be Armadillo-backed since ≤3D
    CHECK(tensor.storage().getStorageType() == TensorStorageType::Armadillo);
}

TEST_CASE("TensorData createND 3D", "[TensorData]") {
    // 2 × 3 × 2 = 12 elements
    std::vector<float> data(12);
    for (std::size_t i = 0; i < 12; ++i) {
        data[i] = static_cast<float>(i + 1);
    }

    auto tensor = TensorData::createND(
            data, {{"batch", 2}, {"height", 3}, {"width", 2}});

    CHECK(tensor.ndim() == 3);
    CHECK(tensor.shape() == std::vector<std::size_t>{2, 3, 2});
    CHECK(tensor.storage().getStorageType() == TensorStorageType::Armadillo);
}

TEST_CASE("TensorData createND 4D (Dense fallback)", "[TensorData]") {
    // 2 × 2 × 2 × 3 = 24 elements
    std::vector<float> data(24);
    for (std::size_t i = 0; i < 24; ++i) {
        data[i] = static_cast<float>(i);
    }

    auto tensor = TensorData::createND(
            data, {{"batch", 2}, {"channel", 2}, {"height", 2}, {"width", 3}});

    CHECK(tensor.ndim() == 4);
    CHECK(tensor.shape() == std::vector<std::size_t>{2, 2, 2, 3});
    CHECK(tensor.storage().getStorageType() == TensorStorageType::Dense);

    // Verify element access
    std::vector<std::size_t> idx = {0, 0, 0, 0};
    CHECK_THAT(tensor.at(idx), WithinAbs(0.0f, 1e-5));
    idx = {1, 1, 1, 2};
    CHECK_THAT(tensor.at(idx), WithinAbs(23.0f, 1e-5));
}

TEST_CASE("TensorData createND error: empty axes", "[TensorData]") {
    CHECK_THROWS_AS(
            TensorData::createND({}, {}),
            std::invalid_argument);
}

// =============================================================================
// createFromArmadillo
// =============================================================================

TEST_CASE("TensorData createFromArmadillo matrix", "[TensorData]") {
    arma::fmat const m = {{1.0f, 2.0f, 3.0f},
                          {4.0f, 5.0f, 6.0f}};

    auto tensor = TensorData::createFromArmadillo(m, {"x", "y", "z"});

    CHECK(tensor.ndim() == 2);
    CHECK(tensor.shape() == std::vector<std::size_t>{2, 3});
    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.columnNames() == std::vector<std::string>{"x", "y", "z"});
    CHECK(tensor.storage().getStorageType() == TensorStorageType::Armadillo);

    // Zero-copy access
    auto const & mat_ref = tensor.asArmadilloMatrix();
    CHECK(mat_ref.n_rows == 2);
    CHECK(mat_ref.n_cols == 3);
    CHECK_THAT(mat_ref(0, 0), WithinAbs(1.0f, 1e-5));
    CHECK_THAT(mat_ref(1, 2), WithinAbs(6.0f, 1e-5));
}

TEST_CASE("TensorData createFromArmadillo cube", "[TensorData]") {
    arma::fcube c(2, 3, 4);// 2 rows, 3 cols, 4 slices
    c.fill(1.0f);

    auto tensor = TensorData::createFromArmadillo(std::move(c));

    CHECK(tensor.ndim() == 3);
    // ArmadilloTensorStorage maps cube(n_rows, n_cols, n_slices) to shape [n_slices, n_rows, n_cols]
    CHECK(tensor.shape() == std::vector<std::size_t>{4, 2, 3});
    CHECK(tensor.storage().getStorageType() == TensorStorageType::Armadillo);
}

TEST_CASE("TensorData createFromArmadillo cube with custom axes", "[TensorData]") {
    arma::fcube c(2, 3, 4);
    c.fill(2.0f);

    auto tensor = TensorData::createFromArmadillo(
            std::move(c), {{"time", 4}, {"row", 2}, {"col", 3}});

    CHECK(tensor.ndim() == 3);
    auto const & dims = tensor.dimensions();
    auto time_ax = dims.findAxis("time");
    REQUIRE(time_ax.has_value());
    CHECK(dims.axis(time_ax.value()).size == 4);
}

// =============================================================================
// createOrdinal2D
// =============================================================================

TEST_CASE("TensorData createOrdinal2D", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto tensor = TensorData::createOrdinal2D(data, 2, 2, {"col_a", "col_b"});

    CHECK(tensor.ndim() == 2);
    CHECK(tensor.numRows() == 2);
    CHECK(tensor.rowType() == RowType::Ordinal);
    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.getTimeFrame() == nullptr);
}

// =============================================================================
// materializeFlat
// =============================================================================

TEST_CASE("TensorData materializeFlat on 2D returns row-major data", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    auto tensor = TensorData::createOrdinal2D(data, 2, 3);

    auto flat = tensor.materializeFlat();
    REQUIRE(flat.size() == 6);
    // Row-major: row 0 = {1, 2, 3}, row 1 = {4, 5, 6}
    CHECK_THAT(flat[0], WithinAbs(1.0f, 1e-5));
    CHECK_THAT(flat[1], WithinAbs(2.0f, 1e-5));
    CHECK_THAT(flat[2], WithinAbs(3.0f, 1e-5));
    CHECK_THAT(flat[3], WithinAbs(4.0f, 1e-5));
    CHECK_THAT(flat[4], WithinAbs(5.0f, 1e-5));
    CHECK_THAT(flat[5], WithinAbs(6.0f, 1e-5));
}

TEST_CASE("TensorData materializeFlat on empty tensor returns empty", "[TensorData]") {
    TensorData const tensor;
    CHECK(tensor.materializeFlat().empty());
}

// =============================================================================
// Backend Conversion
// =============================================================================

TEST_CASE("TensorData toArmadillo on already-armadillo is identity", "[TensorData]") {
    arma::fmat const m = {{1.0f, 2.0f}, {3.0f, 4.0f}};
    auto tensor = TensorData::createFromArmadillo(m);
    auto converted = tensor.toArmadillo();

    CHECK(converted.storage().getStorageType() == TensorStorageType::Armadillo);
    CHECK(converted.ndim() == 2);
}

TEST_CASE("TensorData toArmadillo on 4D throws", "[TensorData]") {
    std::vector<float> const data(24, 1.0f);
    auto tensor = TensorData::createND(
            data, {{"a", 2}, {"b", 3}, {"c", 2}, {"d", 2}});

    CHECK_THROWS_AS(tensor.toArmadillo(), std::logic_error);
}

TEST_CASE("TensorData asArmadilloMatrix on empty throws", "[TensorData]") {
    TensorData const tensor;
    CHECK_THROWS_AS(tensor.asArmadilloMatrix(), std::logic_error);
}

TEST_CASE("TensorData asArmadilloCube on 2D Armadillo throws", "[TensorData]") {
    arma::fmat const m = {{1.0f, 2.0f}};
    auto tensor = TensorData::createFromArmadillo(m);
    CHECK_THROWS(tensor.asArmadilloCube());// ArmadilloTensorStorage::cube() throws
}

// =============================================================================
// materialize
// =============================================================================

TEST_CASE("TensorData materialize creates independent copy", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto tensor = TensorData::createOrdinal2D(data, 2, 2);
    auto materialized = tensor.materialize();

    CHECK(materialized.ndim() == 2);
    CHECK(materialized.shape() == std::vector<std::size_t>{2, 2});
    CHECK_FALSE(materialized.isEmpty());
}

// =============================================================================
// setData
// =============================================================================

TEST_CASE("TensorData setData replaces storage", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    CHECK(tensor.ndim() == 2);

    // Replace with 1D data
    tensor.setData({10.0f, 20.0f, 30.0f}, {3});
    CHECK(tensor.ndim() == 1);
    CHECK(tensor.shape() == std::vector<std::size_t>{3});
    CHECK(tensor.numRows() == 3);
    CHECK(tensor.rowType() == RowType::Ordinal);
}

TEST_CASE("TensorData setData notifies observers", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2);

    bool notified = false;
    (void) tensor.addObserver([&notified]() { notified = true; });

    tensor.setData({10.0f, 20.0f, 30.0f}, {3});
    CHECK(notified);
}

TEST_CASE("TensorData setData error: empty shape", "[TensorData]") {
    TensorData tensor;
    CHECK_THROWS_AS(tensor.setData({1.0f}, {}), std::invalid_argument);
}

// =============================================================================
// TimeFrame Management
// =============================================================================

TEST_CASE("TensorData setTimeFrame and getTimeFrame", "[TensorData]") {
    TensorData tensor;
    CHECK(tensor.getTimeFrame() == nullptr);

    auto tf = makeTimeFrame(50);
    tensor.setTimeFrame(tf);
    CHECK(tensor.getTimeFrame() == tf);

    tensor.setTimeFrame(nullptr);
    CHECK(tensor.getTimeFrame() == nullptr);
}

TEST_CASE("TensorData setTimeFrame populates null row clock and replaceRowTimeFrame updates matching row clock",
          "[TensorData][TimeFrame]") {
    auto tf_a = makeTimeFrame(10);
    auto tf_b = makeTimeFrame(10);
    auto tf_c = makeTimeFrame(10);

    // TimeFrameIndex tensor constructed with nullptr clock gets row clock populated on setTimeFrame
    auto ts = TimeIndexStorageFactory::createDenseFromZero(3);
    auto td_null = TensorData::createTimeSeries2D({1.0f, 2.0f, 3.0f}, 3, 1, ts, nullptr);
    REQUIRE(td_null.rows().timeFrame() == nullptr);
    td_null.setTimeFrame(tf_a);
    CHECK(td_null.getTimeFrame() == tf_a);
    CHECK(td_null.rows().timeFrame() == tf_a);

    // Distinct non-null row clock is preserved by setTimeFrame (cross-clock container registration)
    td_null.setTimeFrame(tf_b);
    CHECK(td_null.getTimeFrame() == tf_b);
    CHECK(td_null.rows().timeFrame() == tf_a);

    // replaceRowTimeFrame only updates when expected_old matches rows().timeFrame()
    CHECK_FALSE(td_null.replaceRowTimeFrame(tf_b, tf_c));
    CHECK(td_null.rows().timeFrame() == tf_a);
    CHECK(td_null.replaceRowTimeFrame(tf_a, tf_c));
    CHECK(td_null.rows().timeFrame() == tf_c);

    // Untimed EntityId row descriptor is not given a clock by setTimeFrame
    auto td_eid = TensorData::createFromEntityIds(
            {1.0f, 2.0f}, 2, 1, std::vector<EntityId>{EntityId{1}, EntityId{2}}, nullptr);
    td_eid.setTimeFrame(tf_a);
    CHECK(td_eid.getTimeFrame() == tf_a);
    CHECK(td_eid.rows().timeFrame() == nullptr);

    // LazyColumnTensorStorage cache is invalidated when replaceRowTimeFrame changes the row clock
    int compute_count = 0;
    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{
            .name = "c0",
            .provider = [&compute_count]() -> std::vector<float> {
                ++compute_count;
                return {static_cast<float>(compute_count), static_cast<float>(compute_count)};
            },
            .cache = {}});
    auto td_lazy = TensorData::createFromLazyColumns(
            2,
            std::move(cols),
            RowDescriptor::fromTimeIndices(
                    TimeIndexStorageFactory::createDenseFromZero(2), tf_a));
    auto const v1 = td_lazy.getColumn("c0");
    REQUIRE(compute_count == 1);
    CHECK(v1[0] == 1.0f);

    CHECK(td_lazy.replaceRowTimeFrame(tf_a, tf_b));
    CHECK(td_lazy.rows().timeFrame() == tf_b);
    auto const v2 = td_lazy.getColumn("c0");
    CHECK(compute_count == 2);
    CHECK(v2[0] == 2.0f);
}

// =============================================================================
// Column Names
// =============================================================================

TEST_CASE("TensorData setColumnNames after construction", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);
    CHECK_FALSE(tensor.hasNamedColumns());

    tensor.setColumnNames({"x", "y"});
    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.columnNames() == std::vector<std::string>{"x", "y"});

    auto col = tensor.getColumn("x");
    REQUIRE(col.size() == 2);
}

// =============================================================================
// Copy and Move Semantics
// =============================================================================

TEST_CASE("TensorData copy semantics", "[TensorData]") {
    auto original = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, {"a", "b"});

    // Copy construction
    auto copy = original;// NOLINT(performance-unnecessary-copy-initialization)
    CHECK(copy.ndim() == 2);
    CHECK(copy.shape() == std::vector<std::size_t>{2, 2});
    CHECK(copy.hasNamedColumns());

    // Verify data integrity
    std::vector<std::size_t> idx = {0, 0};
    CHECK_THAT(copy.at(idx), WithinAbs(1.0f, 1e-5));
}

TEST_CASE("TensorData move semantics", "[TensorData]") {
    auto original = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    auto moved = std::move(original);
    CHECK(moved.ndim() == 2);
    CHECK_FALSE(moved.isEmpty());
}

// =============================================================================
// Observer Integration
// =============================================================================

TEST_CASE("TensorData observer registration and notification", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2);

    int notify_count = 0;
    auto id = tensor.addObserver([&notify_count]() { ++notify_count; });

    // setData should fire observer
    tensor.setData({10.0f, 20.0f, 30.0f}, {3});
    CHECK(notify_count == 1);

    tensor.setData({1.0f}, {1});
    CHECK(notify_count == 2);

    // Remove observer
    tensor.removeObserver(id);
    tensor.setData({1.0f, 2.0f}, {2});
    CHECK(notify_count == 2);// no more notifications
}

// =============================================================================
// DataTraits
// =============================================================================

TEST_CASE("TensorData DataTraits are correct", "[TensorData]") {
    using Traits = TensorData::DataTraits;

    STATIC_CHECK_FALSE(Traits::is_ragged);
    STATIC_CHECK(Traits::is_temporal);
    STATIC_CHECK_FALSE(Traits::has_entity_ids);
    STATIC_CHECK_FALSE(Traits::is_spatial);

    STATIC_CHECK(std::is_same_v<Traits::container_type, TensorData>);
    STATIC_CHECK(std::is_same_v<Traits::element_type, float>);
}

TEST_CASE("TensorData satisfies HasDataTraits concept", "[TensorData]") {
    STATIC_CHECK(Neuralyzer::TypeTraits::HasDataTraits<TensorData>);
    STATIC_CHECK(Neuralyzer::TypeTraits::TemporalContainer<TensorData>);
    STATIC_CHECK_FALSE(Neuralyzer::TypeTraits::RaggedContainer<TensorData>);
    STATIC_CHECK_FALSE(Neuralyzer::TypeTraits::EntityTrackedContainer<TensorData>);
    STATIC_CHECK_FALSE(Neuralyzer::TypeTraits::SpatialContainer<TensorData>);
}

// =============================================================================
// Storage Access
// =============================================================================

TEST_CASE("TensorData storage() provides backend access", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    auto const & wrapper = tensor.storage();
    CHECK(wrapper.isValid());
    CHECK(wrapper.totalElements() == 4);

    // Type recovery for Armadillo backend
    auto const * arma = wrapper.tryGetAs<ArmadilloTensorStorage>();
    CHECK(arma != nullptr);
}

TEST_CASE("TensorData storage type for 4D is Dense", "[TensorData]") {
    std::vector<float> const data(24, 1.0f);
    auto tensor = TensorData::createND(
            data, {{"a", 2}, {"b", 3}, {"c", 2}, {"d", 2}});

    CHECK(tensor.storage().getStorageType() == TensorStorageType::Dense);

    auto const * dense = tensor.storage().tryGetAs<DenseTensorStorage>();
    CHECK(dense != nullptr);
}

// =============================================================================
// Edge Cases
// =============================================================================

TEST_CASE("TensorData 1D tensor via createND", "[TensorData]") {
    std::vector<float> const data = {1.0f, 2.0f, 3.0f};
    auto tensor = TensorData::createND(data, {{"values", 3}});

    CHECK(tensor.ndim() == 1);
    CHECK(tensor.shape() == std::vector<std::size_t>{3});
    CHECK(tensor.numRows() == 3);   // ordinal rows = axis(0).size
    CHECK(tensor.numColumns() == 1);// 1D gets numColumns() == 1
}

TEST_CASE("TensorData getColumn on empty throws", "[TensorData]") {
    TensorData const tensor;
    CHECK_THROWS_AS(tensor.getColumn(0), std::runtime_error);
}

TEST_CASE("TensorData getColumn out of range throws", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2);
    CHECK_THROWS_AS(tensor.getColumn(5), std::out_of_range);
}

TEST_CASE("TensorData getColumn by nonexistent name throws", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f}, 1, 2, {"a", "b"});
    CHECK_THROWS_AS(tensor.getColumn("nonexistent"), std::invalid_argument);
}

TEST_CASE("TensorData at on empty throws", "[TensorData]") {
    TensorData const tensor;
    std::vector<std::size_t> idx = {0};
    CHECK_THROWS_AS(tensor.at(idx), std::runtime_error);
}

TEST_CASE("TensorData row on empty throws", "[TensorData]") {
    TensorData const tensor;
    CHECK_THROWS_AS(tensor.row(0), std::runtime_error);
}

TEST_CASE("TensorData row out of range throws", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2);
    CHECK_THROWS_AS(tensor.row(5), std::out_of_range);
}

TEST_CASE("TensorData flatData on empty throws", "[TensorData]") {
    TensorData const tensor;
    CHECK_THROWS_AS(tensor.flatData(), std::runtime_error);
}

// =============================================================================
// RowDescriptor access through TensorData
// =============================================================================

TEST_CASE("TensorData rows() returns correct descriptor for time-indexed", "[TensorData]") {
    auto ts = makeDenseTimeStorage(3);
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createTimeSeries2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2, ts, tf);

    auto const & rows = tensor.rows();
    CHECK(rows.type() == RowType::TimeFrameIndex);
    CHECK(rows.count() == 3);
    CHECK(rows.timeFrame() != nullptr);
}

TEST_CASE("TensorData rows() returns correct descriptor for intervals", "[TensorData]") {
    auto tf = makeTimeFrame(100);
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{10}},
            {TimeFrameIndex{20}, TimeFrameIndex{30}}};

    auto tensor = TensorData::createFromIntervals(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, intervals, tf);

    auto const & rows = tensor.rows();
    CHECK(rows.type() == RowType::Interval);
    CHECK(rows.count() == 2);
    auto spans = rows.intervals();
    REQUIRE(spans.size() == 2);
}

// =============================================================================
// DimensionDescriptor access through TensorData
// =============================================================================

TEST_CASE("TensorData dimensions() provides axis lookup", "[TensorData]") {
    auto ts = makeDenseTimeStorage(3);
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createTimeSeries2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2, ts, tf);

    auto const & dims = tensor.dimensions();
    CHECK(dims.ndim() == 2);
    CHECK(dims.is2D());

    auto time_idx = dims.findAxis("time");
    REQUIRE(time_idx.has_value());
    CHECK(time_idx.value() == 0);
    CHECK(dims.axis(0).size == 3);

    auto chan_idx = dims.findAxis("channel");
    REQUIRE(chan_idx.has_value());
    CHECK(chan_idx.value() == 1);
    CHECK(dims.axis(1).size == 2);
}

// =============================================================================
// LibTorch-Specific Tests
// =============================================================================

#ifdef TENSOR_BACKEND_LIBTORCH

#include "Tensors/storage/LibTorchTensorStorage.hpp"


TEST_CASE("TensorData toLibTorch from Armadillo backend", "[TensorData][LibTorch]") {
    // Create with Armadillo backend, then convert
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 2, 3);

    CHECK(tensor.storage().getStorageType() == TensorStorageType::Armadillo);

    auto torch_tensor = tensor.toLibTorch();
    CHECK(torch_tensor.storage().getStorageType() == TensorStorageType::LibTorch);

    // Data should be preserved
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{0, 2}), WithinAbs(3.0f, 1e-5f));
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(4.0f, 1e-5f));
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{1, 2}), WithinAbs(6.0f, 1e-5f));
}

TEST_CASE("TensorData toLibTorch preserves metadata", "[TensorData][LibTorch]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 2, 3,
            {"a", "b", "c"});

    auto torch_tensor = tensor.toLibTorch();

    // Column names preserved
    CHECK(torch_tensor.hasNamedColumns());
    CHECK(torch_tensor.columnNames().size() == 3);
    CHECK(torch_tensor.columnNames()[0] == "a");
    CHECK(torch_tensor.columnNames()[1] == "b");
    CHECK(torch_tensor.columnNames()[2] == "c");

    // Dimensions preserved
    CHECK(torch_tensor.ndim() == 2);
    CHECK(torch_tensor.numRows() == 2);
    CHECK(torch_tensor.numColumns() == 3);
}

TEST_CASE("TensorData toLibTorch strided path produces contiguous tensor",
          "[TensorData][LibTorch]") {
    // Build a non-trivial Armadillo-backed tensor to exercise the strided path
    arma::fmat mat(100, 8);
    for (arma::uword c = 0; c < mat.n_cols; ++c) {
        for (arma::uword r = 0; r < mat.n_rows; ++r) {
            mat(r, c) = static_cast<float>(r * mat.n_cols + c);
        }
    }
    auto tensor = TensorData::createFromArmadillo(std::move(mat));
    REQUIRE(tensor.storage().getStorageType() == TensorStorageType::Armadillo);

    auto torch_tensor = tensor.toLibTorch();
    REQUIRE(torch_tensor.storage().getStorageType() == TensorStorageType::LibTorch);

    // The underlying at::Tensor must be contiguous (row-major)
    auto const * torch_storage =
            torch_tensor.storage().tryGetAs<LibTorchTensorStorage>();
    REQUIRE(torch_storage != nullptr);
    CHECK(torch_storage->tensor().is_contiguous());

    // Verify every element matches the original
    for (std::size_t r = 0; r < 100; ++r) {
        for (std::size_t c = 0; c < 8; ++c) {
            auto const expected = static_cast<float>(r * 8 + c);
            auto const actual = torch_tensor.at(std::vector<std::size_t>{r, c});
            CHECK_THAT(actual, WithinAbs(expected, 1e-5f));
        }
    }
}

TEST_CASE("TensorData toLibTorch strided path handles single-column matrix",
          "[TensorData][LibTorch]") {
    // createFromArmadillo(fvec) implicitly converts to an Nx1 matrix.
    arma::fvec vec = {10.0f, 20.0f, 30.0f, 40.0f, 50.0f};
    auto tensor = TensorData::createFromArmadillo(std::move(vec));
    REQUIRE(tensor.storage().getStorageType() == TensorStorageType::Armadillo);

    auto torch_tensor = tensor.toLibTorch();
    REQUIRE(torch_tensor.storage().getStorageType() == TensorStorageType::LibTorch);

    auto const * torch_storage =
            torch_tensor.storage().tryGetAs<LibTorchTensorStorage>();
    REQUIRE(torch_storage != nullptr);
    CHECK(torch_storage->tensor().is_contiguous());

    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(10.0f, 1e-5f));
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(30.0f, 1e-5f));
    CHECK_THAT(torch_tensor.at(std::vector<std::size_t>{4, 0}), WithinAbs(50.0f, 1e-5f));
}

TEST_CASE("TensorData toLibTorch round-trip preserves values",
          "[TensorData][LibTorch]") {
    // Armadillo → LibTorch → Armadillo → verify values
    auto const original = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f,
             4.0f, 5.0f, 6.0f,
             7.0f, 8.0f, 9.0f},
            3, 3);

    auto torch_result = original.toLibTorch();
    auto back = torch_result.toArmadillo();

    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK_THAT(back.at(std::vector<std::size_t>{r, c}),
                       WithinAbs(original.at(std::vector<std::size_t>{r, c}), 1e-5f));
        }
    }
}


#endif// TENSOR_BACKEND_LIBTORCH

// =============================================================================
// Row Mutation: appendRow
// =============================================================================

TEST_CASE("TensorData appendRow to ordinal 2D tensor", "[TensorData]") {
    // Start with a 3×2 ordinal tensor
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2,
            {"col_a", "col_b"});

    REQUIRE(tensor.numRows() == 3);
    REQUIRE(tensor.numColumns() == 2);

    // Append a row
    std::vector<float> new_row = {7.0f, 8.0f};
    tensor.appendRow(new_row);

    CHECK(tensor.numRows() == 4);
    CHECK(tensor.numColumns() == 2);
    CHECK(tensor.shape() == std::vector<std::size_t>{4, 2});
    CHECK(tensor.rowType() == RowType::Ordinal);

    // Verify the new row data
    auto row_data = tensor.row(3);
    REQUIRE(row_data.size() == 2);
    CHECK_THAT(row_data[0], WithinAbs(7.0f, 1e-5f));
    CHECK_THAT(row_data[1], WithinAbs(8.0f, 1e-5f));

    // Verify original data is intact
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 1}), WithinAbs(6.0f, 1e-5f));
}

TEST_CASE("TensorData appendRow notifies observers", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    int call_count = 0;
    (void) tensor.addObserver([&call_count]() { ++call_count; });

    std::vector<float> new_row = {5.0f, 6.0f};
    tensor.appendRow(new_row);

    CHECK(call_count == 1);
}

TEST_CASE("TensorData appendRow with interval rows", "[TensorData]") {
    auto tf = makeTimeFrame(1000);
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{10}},
            {TimeFrameIndex{10}, TimeFrameIndex{20}}};
    auto tensor = TensorData::createFromIntervals(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, intervals, tf);

    REQUIRE(tensor.rowType() == RowType::Interval);
    REQUIRE(tensor.numRows() == 2);

    std::vector<float> new_row = {5.0f, 6.0f};
    TimeFrameInterval const new_interval{TimeFrameIndex{20}, TimeFrameIndex{30}};
    tensor.appendRow(new_row, new_interval);

    CHECK(tensor.numRows() == 3);
    auto row_data = tensor.row(2);
    CHECK_THAT(row_data[0], WithinAbs(5.0f, 1e-5f));
    CHECK_THAT(row_data[1], WithinAbs(6.0f, 1e-5f));

    // Verify the interval was recorded
    auto const & row_desc = tensor.rows();
    auto ivs = row_desc.intervals();
    REQUIRE(ivs.size() == 3);
    CHECK(ivs[2].start == TimeFrameIndex{20});
    CHECK(ivs[2].end == TimeFrameIndex{30});
}

TEST_CASE("TensorData appendRow rejects wrong size", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<float> bad_row = {1.0f, 2.0f, 3.0f};// wrong size
    CHECK_THROWS_AS(tensor.appendRow(bad_row), std::invalid_argument);
}

TEST_CASE("TensorData appendRow rejects non-2D tensor", "[TensorData]") {
    auto tensor = TensorData::createND(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f},
            {{"d0", 2}, {"d1", 2}, {"d2", 2}});

    std::vector<float> row = {1.0f, 2.0f};
    CHECK_THROWS_AS(tensor.appendRow(row), std::logic_error);
}

TEST_CASE("TensorData appendRow rejects TimeFrameIndex rows", "[TensorData]") {
    auto ts = makeDenseTimeStorage(2);
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createTimeSeries2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, ts, tf);

    std::vector<float> row = {5.0f, 6.0f};
    CHECK_THROWS_AS(tensor.appendRow(row), std::logic_error);
}

// =============================================================================
// Row Mutation: insertRow
// =============================================================================

TEST_CASE("TensorData insertRow at beginning", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<float> new_row = {-1.0f, -2.0f};
    tensor.insertRow(0, new_row);

    CHECK(tensor.numRows() == 3);
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(-1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 1}), WithinAbs(-2.0f, 1e-5f));
    // Original first row shifted to index 1
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 1}), WithinAbs(2.0f, 1e-5f));
}

TEST_CASE("TensorData insertRow in middle", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2);

    std::vector<float> new_row = {10.0f, 20.0f};
    tensor.insertRow(1, new_row);

    CHECK(tensor.numRows() == 4);
    // Row 0: original
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    // Row 1: inserted
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(10.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 1}), WithinAbs(20.0f, 1e-5f));
    // Row 2: was row 1
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(3.0f, 1e-5f));
}

TEST_CASE("TensorData insertRow at end equals append", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<float> new_row = {5.0f, 6.0f};
    tensor.insertRow(2, new_row);// index == numRows

    CHECK(tensor.numRows() == 3);
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(5.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 1}), WithinAbs(6.0f, 1e-5f));
}

TEST_CASE("TensorData insertRow with interval", "[TensorData]") {
    auto tf = makeTimeFrame(1000);
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{10}},
            {TimeFrameIndex{20}, TimeFrameIndex{30}}};
    auto tensor = TensorData::createFromIntervals(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2, intervals, tf);

    std::vector<float> new_row = {10.0f, 20.0f};
    TimeFrameInterval const new_interval{TimeFrameIndex{10}, TimeFrameIndex{20}};
    tensor.insertRow(1, new_row, new_interval);

    CHECK(tensor.numRows() == 3);

    // Check data
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(10.0f, 1e-5f));

    // Check intervals are in order
    auto ivs = tensor.rows().intervals();
    REQUIRE(ivs.size() == 3);
    CHECK(ivs[0].start == TimeFrameIndex{0});
    CHECK(ivs[1].start == TimeFrameIndex{10});
    CHECK(ivs[2].start == TimeFrameIndex{20});
}

TEST_CASE("TensorData insertRow rejects out-of-range index", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<float> row = {5.0f, 6.0f};
    CHECK_THROWS_AS(tensor.insertRow(3, row), std::out_of_range);// > numRows
}

TEST_CASE("TensorData multiple appendRow calls accumulate correctly", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f}, 1, 2);

    for (int i = 1; i <= 5; ++i) {
        auto val = static_cast<float>(i * 10);
        std::vector<float> row = {val, val + 1.0f};
        tensor.appendRow(row);
    }

    CHECK(tensor.numRows() == 6);
    CHECK_THAT(tensor.at(std::vector<std::size_t>{5, 0}), WithinAbs(50.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{5, 1}), WithinAbs(51.0f, 1e-5f));
}

// =============================================================================
// Row Mutation: setRow
// =============================================================================

TEST_CASE("TensorData setRow overwrites existing row", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<float> new_data = {10.0f, 20.0f};
    tensor.setRow(0, new_data);

    CHECK(tensor.numRows() == 2);// unchanged
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(10.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 1}), WithinAbs(20.0f, 1e-5f));
    // Second row untouched
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(3.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 1}), WithinAbs(4.0f, 1e-5f));
}

TEST_CASE("TensorData setRow notifies observers", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D({1.0f, 2.0f}, 1, 2);
    int count = 0;
    (void) tensor.addObserver([&count]() { ++count; });
    std::vector<float> row = {10.0f, 20.0f};
    tensor.setRow(0, row);
    CHECK(count == 1);
}

TEST_CASE("TensorData setRow rejects out-of-range index", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);
    std::vector<float> row = {10.0f, 20.0f};
    CHECK_THROWS_AS(tensor.setRow(2, row), std::out_of_range);
}

TEST_CASE("TensorData setRow rejects wrong size", "[TensorData]") {
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);
    std::vector<float> bad_row = {10.0f};
    CHECK_THROWS_AS(tensor.setRow(0, bad_row), std::invalid_argument);
}

TEST_CASE("TensorData setRow rejects non-2D tensor", "[TensorData]") {
    auto tensor = TensorData::createND(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f},
            {{"d0", 2}, {"d1", 2}, {"d2", 2}});
    std::vector<float> row = {10.0f, 20.0f};
    CHECK_THROWS_AS(tensor.setRow(0, row), std::logic_error);
}

// =============================================================================
// Row Mutation: upsertRows
// =============================================================================

TEST_CASE("TensorData upsertRows into empty tensor creates time-indexed rows", "[TensorData]") {
    TensorData tensor;
    auto tf = makeTimeFrame(100);

    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {5, {1.0f, 2.0f}},
            {10, {3.0f, 4.0f}},
            {15, {5.0f, 6.0f}}};

    tensor.upsertRows(rows, tf);

    CHECK(tensor.numRows() == 3);
    CHECK(tensor.numColumns() == 2);
    CHECK(tensor.rowType() == RowType::TimeFrameIndex);

    // Verify data at each position
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(3.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(5.0f, 1e-5f));

    // Verify time indices
    auto const & ts = tensor.rows().timeStorage();
    CHECK(ts.getTimeFrameIndexAt(0) == TimeFrameIndex{5});
    CHECK(ts.getTimeFrameIndexAt(1) == TimeFrameIndex{10});
    CHECK(ts.getTimeFrameIndexAt(2) == TimeFrameIndex{15});
}

TEST_CASE("TensorData upsertRows appends to existing time-indexed tensor", "[TensorData]") {
    auto tf = makeTimeFrame(100);
    auto time_storage = TimeIndexStorageFactory::createFromTimeIndices(
            {TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});

    auto tensor = TensorData::createTimeSeries2D(
            {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f},
            3, 2, time_storage, tf);

    // Append frames 4 and 5
    std::vector<std::pair<int, std::vector<float>>> const new_rows = {
            {4, {70.0f, 80.0f}},
            {5, {90.0f, 100.0f}}};

    tensor.upsertRows(new_rows, tf);

    CHECK(tensor.numRows() == 5);

    // Original rows preserved
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(10.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(50.0f, 1e-5f));

    // New rows added
    CHECK_THAT(tensor.at(std::vector<std::size_t>{3, 0}), WithinAbs(70.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{4, 0}), WithinAbs(90.0f, 1e-5f));
}

TEST_CASE("TensorData upsertRows overwrites overlapping frames", "[TensorData]") {
    auto tf = makeTimeFrame(100);
    auto time_storage = TimeIndexStorageFactory::createFromTimeIndices(
            {TimeFrameIndex{1}, TimeFrameIndex{2}, TimeFrameIndex{3}});

    auto tensor = TensorData::createTimeSeries2D(
            {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f},
            3, 2, time_storage, tf);

    // Overwrite frame 2 and add frame 4
    std::vector<std::pair<int, std::vector<float>>> const new_rows = {
            {2, {99.0f, 88.0f}},
            {4, {77.0f, 66.0f}}};

    tensor.upsertRows(new_rows, tf);

    CHECK(tensor.numRows() == 4);

    // Frame 1 preserved
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(10.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 1}), WithinAbs(20.0f, 1e-5f));

    // Frame 2 overwritten
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(99.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 1}), WithinAbs(88.0f, 1e-5f));

    // Frame 3 preserved
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(50.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 1}), WithinAbs(60.0f, 1e-5f));

    // Frame 4 added
    CHECK_THAT(tensor.at(std::vector<std::size_t>{3, 0}), WithinAbs(77.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{3, 1}), WithinAbs(66.0f, 1e-5f));
}

TEST_CASE("TensorData upsertRows batch1 then batch2 overlapping scenario", "[TensorData]") {
    // Simulate: batch predict 1-10, then batch predict 5-15
    auto tf = makeTimeFrame(100);
    TensorData tensor;

    // Batch 1: frames 1-10
    std::vector<std::pair<int, std::vector<float>>> batch1;
    for (int i = 1; i <= 10; ++i) {
        batch1.emplace_back(i, std::vector<float>{static_cast<float>(i), static_cast<float>(i * 10)});
    }
    tensor.upsertRows(batch1, tf);
    CHECK(tensor.numRows() == 10);

    // Batch 2: frames 5-15 (overwrites 5-10, adds 11-15)
    std::vector<std::pair<int, std::vector<float>>> batch2;
    for (int i = 5; i <= 15; ++i) {
        batch2.emplace_back(i, std::vector<float>{static_cast<float>(i + 100), static_cast<float>(i * 100)});
    }
    tensor.upsertRows(batch2, tf);
    CHECK(tensor.numRows() == 15);

    // Frames 1-4 from batch1 preserved
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{3, 0}), WithinAbs(4.0f, 1e-5f));

    // Frames 5-10 overwritten by batch2
    CHECK_THAT(tensor.at(std::vector<std::size_t>{4, 0}), WithinAbs(105.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{9, 0}), WithinAbs(110.0f, 1e-5f));

    // Frames 11-15 added by batch2
    CHECK_THAT(tensor.at(std::vector<std::size_t>{10, 0}), WithinAbs(111.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{14, 0}), WithinAbs(115.0f, 1e-5f));
}

TEST_CASE("TensorData upsertRows from ordinal tensor preserves data", "[TensorData]") {
    // Start with ordinal tensor, upsert treats row indices as frame indices
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    // Original rows 0 and 1 become frames 0 and 1; add frame 5
    std::vector<std::pair<int, std::vector<float>>> const new_rows = {
            {5, {50.0f, 60.0f}}};

    tensor.upsertRows(new_rows, tf);

    CHECK(tensor.numRows() == 3);
    CHECK(tensor.rowType() == RowType::TimeFrameIndex);

    // Original data at frames 0,1 preserved
    CHECK_THAT(tensor.at(std::vector<std::size_t>{0, 0}), WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(3.0f, 1e-5f));
    // New data at frame 5
    CHECK_THAT(tensor.at(std::vector<std::size_t>{2, 0}), WithinAbs(50.0f, 1e-5f));
}

TEST_CASE("TensorData upsertRows notifies observers", "[TensorData]") {
    TensorData tensor;
    auto tf = makeTimeFrame(100);

    int count = 0;
    (void) tensor.addObserver([&count]() { ++count; });

    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {0, {1.0f, 2.0f}}};
    tensor.upsertRows(rows, tf);

    CHECK(count == 1);
}

TEST_CASE("TensorData upsertRows rejects empty frame_rows", "[TensorData]") {
    TensorData tensor;
    auto tf = makeTimeFrame(100);
    std::vector<std::pair<int, std::vector<float>>> const empty;
    CHECK_THROWS_AS(tensor.upsertRows(empty, tf), std::invalid_argument);
}

TEST_CASE("TensorData upsertRows rejects null time_frame", "[TensorData]") {
    TensorData tensor;
    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {0, {1.0f}}};
    CHECK_THROWS_AS(tensor.upsertRows(rows, nullptr), std::invalid_argument);
}

TEST_CASE("TensorData upsertRows rejects inconsistent row sizes", "[TensorData]") {
    TensorData tensor;
    auto tf = makeTimeFrame(100);
    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {0, {1.0f, 2.0f}},
            {1, {3.0f}}};// wrong size
    CHECK_THROWS_AS(tensor.upsertRows(rows, tf), std::invalid_argument);
}

TEST_CASE("TensorData upsertRows rejects column count mismatch with existing", "[TensorData]") {
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f, 3.0f, 4.0f}, 2, 2);

    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {5, {1.0f, 2.0f, 3.0f}}};// 3 cols vs existing 2
    CHECK_THROWS_AS(tensor.upsertRows(rows, tf), std::invalid_argument);
}

TEST_CASE("TensorData upsertRows preserves column names", "[TensorData]") {
    auto tf = makeTimeFrame(100);
    auto tensor = TensorData::createOrdinal2D(
            {1.0f, 2.0f}, 1, 2, {"alpha", "beta"});

    std::vector<std::pair<int, std::vector<float>>> const rows = {
            {5, {10.0f, 20.0f}}};
    tensor.upsertRows(rows, tf);

    CHECK(tensor.hasNamedColumns());
    CHECK(tensor.columnNames().size() == 2);
    CHECK(tensor.columnNames()[0] == "alpha");
    CHECK(tensor.columnNames()[1] == "beta");
}

// =============================================================================
// RowType::EntityId Factories & Copy-on-Write Row Mutations
// =============================================================================

static_assert(!TensorData::DataTraits::has_entity_ids,
              "TensorData must remain a non-owning foreign-key container (has_entity_ids == false)");

TEST_CASE("TensorData createFromEntityIds and CoW appendRow/insertRow", "[TensorData][EntityId]") {
    auto shared_ids = std::make_shared<std::vector<EntityId> const>(
            std::vector<EntityId>{EntityId{11}, EntityId{22}, EntityId{33}});
    auto tensor = TensorData::createFromEntityIds(
            {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f},
            3,
            2,
            shared_ids,
            nullptr,
            {"f0", "f1"});

    REQUIRE(tensor.rowType() == RowType::EntityId);
    REQUIRE(tensor.numRows() == 3);
    REQUIRE(tensor.numColumns() == 2);
    CHECK(tensor.rows().entityIdsPtr().get() == shared_ids.get());

    // Single-arg appendRow and two-arg insertRow must reject EntityId rows
    std::vector<float> const new_row{7.0f, 8.0f};
    CHECK_THROWS_AS(tensor.appendRow(new_row), std::logic_error);
    CHECK_THROWS_AS(tensor.insertRow(0, new_row), std::logic_error);

    // Shallow CoW snapshot must remain completely isolated across both float storage and EntityIds
    TensorData const frozen_snapshot = tensor;
    tensor.appendRow(new_row, EntityId{44});
    std::vector<float> const mid_row{9.0f, 10.0f};
    tensor.insertRow(1, mid_row, EntityId{15});

    REQUIRE(frozen_snapshot.numRows() == 3);
    CHECK(frozen_snapshot.rows().entityIdsPtr().get() == shared_ids.get());
    CHECK(frozen_snapshot.rows().entityIds()[1] == EntityId{22});
    CHECK_THAT(frozen_snapshot.at(std::vector<std::size_t>{1, 0}), WithinAbs(3.0f, 1e-5f));

    REQUIRE(tensor.numRows() == 5);
    auto const ids = tensor.rows().entityIds();
    REQUIRE(ids.size() == 5);
    CHECK(ids[0] == EntityId{11});
    CHECK(ids[1] == EntityId{15});
    CHECK(ids[2] == EntityId{22});
    CHECK(ids[3] == EntityId{33});
    CHECK(ids[4] == EntityId{44});
    CHECK_THAT(tensor.at(std::vector<std::size_t>{1, 0}), WithinAbs(9.0f, 1e-5f));
    CHECK_THAT(tensor.at(std::vector<std::size_t>{4, 1}), WithinAbs(8.0f, 1e-5f));
}

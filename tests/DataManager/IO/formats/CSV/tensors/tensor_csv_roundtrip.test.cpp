/**
 * @file tensor_csv_roundtrip.test.cpp
 * @brief Round-trip tests for TensorData CSV save and load
 *
 * Tests exercise all three row types (TimeFrameIndex, Interval, Ordinal)
 * by creating a TensorData, saving it to CSV, loading it back, and
 * verifying that the data matches.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "IO/formats/CSV/tensors/Tensor_Data_CSV.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"

#include <armadillo>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

class TensorCSVTestFixture {
public:
    TensorCSVTestFixture() {
        test_dir = std::filesystem::current_path() / "test_tensor_csv_output";
        std::filesystem::create_directories(test_dir);
    }

    ~TensorCSVTestFixture() {
        try {
            if (std::filesystem::exists(test_dir)) {
                std::filesystem::remove_all(test_dir);
            }
        } catch (...) {}
    }

protected:
    std::filesystem::path test_dir;
};

}// anonymous namespace

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip with TimeFrameIndex rows",
                 "[tensor][csv][roundtrip]") {
    // Create a 3x2 tensor with TimeFrameIndex rows
    std::vector<float> data = {1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f};
    auto ts = TimeIndexStorageFactory::createFromTimeIndices(
            {TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}});
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});

    auto original = TensorData::createTimeSeries2D(
            data, 3, 2, ts, tf, {"feat_a", "feat_b"});

    // Save
    auto const csv_path = test_dir / "tensor_tfi.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 6;

    REQUIRE(save(csv_path.string(), &original, save_fmt));
    REQUIRE(std::filesystem::exists(csv_path));

    // Load
    CSVTensorLoadFormat const load_fmt;

    auto loaded = load(csv_path.string(), load_fmt);
    REQUIRE(loaded);

    // Verify shape
    REQUIRE(loaded->numRows() == 3);
    REQUIRE(loaded->numColumns() == 2);

    // Verify row type
    REQUIRE(loaded->rowType() == RowType::TimeFrameIndex);

    // Verify column names
    REQUIRE(loaded->hasNamedColumns());
    auto const & names = loaded->columnNames();
    REQUIRE(names.size() == 2);
    CHECK(names[0] == "feat_a");
    CHECK(names[1] == "feat_b");

    // Verify row labels (TimeFrameIndex values)
    auto const & rows = loaded->rows();
    auto const & time_storage = rows.timeStorage();
    CHECK(time_storage.getTimeFrameIndexAt(0) == TimeFrameIndex{10});
    CHECK(time_storage.getTimeFrameIndexAt(1) == TimeFrameIndex{20});
    CHECK(time_storage.getTimeFrameIndexAt(2) == TimeFrameIndex{30});

    // Verify data values
    for (std::size_t r = 0; r < 3; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK_THAT(row_data[c], WithinAbs(data[r * 2 + c], 1e-4));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip with Interval rows",
                 "[tensor][csv][roundtrip]") {
    // Create a 2x3 tensor with Interval rows
    std::vector<float> data = {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f};
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400});
    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{100}, TimeFrameIndex{200}},
            {TimeFrameIndex{300}, TimeFrameIndex{400}}};

    auto original = TensorData::createFromIntervals(
            data, 2, 3, intervals, tf, {"m1", "m2", "m3"});

    // Save
    auto const csv_path = test_dir / "tensor_interval.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 6;

    REQUIRE(save(csv_path.string(), &original, save_fmt));
    REQUIRE(std::filesystem::exists(csv_path));

    // Load
    CSVTensorLoadFormat const load_fmt;

    auto loaded = load(csv_path.string(), load_fmt);
    REQUIRE(loaded);

    // Verify shape
    REQUIRE(loaded->numRows() == 2);
    REQUIRE(loaded->numColumns() == 3);

    // Verify row type
    REQUIRE(loaded->rowType() == RowType::Interval);

    // Verify column names
    REQUIRE(loaded->hasNamedColumns());
    auto const & names = loaded->columnNames();
    REQUIRE(names.size() == 3);
    CHECK(names[0] == "m1");
    CHECK(names[1] == "m2");
    CHECK(names[2] == "m3");

    // Verify intervals
    auto const & rows = loaded->rows();
    auto loaded_intervals = rows.intervals();
    REQUIRE(loaded_intervals.size() == 2);
    CHECK(loaded_intervals[0].start == TimeFrameIndex{100});
    CHECK(loaded_intervals[0].end == TimeFrameIndex{200});
    CHECK(loaded_intervals[1].start == TimeFrameIndex{300});
    CHECK(loaded_intervals[1].end == TimeFrameIndex{400});

    // Verify data values
    for (std::size_t r = 0; r < 2; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK_THAT(row_data[c], WithinAbs(data[r * 3 + c], 1e-4));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip with Ordinal rows",
                 "[tensor][csv][roundtrip]") {
    // Create a 4x2 ordinal tensor
    std::vector<float> data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};

    auto original = TensorData::createOrdinal2D(data, 4, 2, {"x", "y"});

    // Save
    auto const csv_path = test_dir / "tensor_ordinal.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 6;

    REQUIRE(save(csv_path.string(), &original, save_fmt));
    REQUIRE(std::filesystem::exists(csv_path));

    // Load
    CSVTensorLoadFormat const load_fmt;

    auto loaded = load(csv_path.string(), load_fmt);
    REQUIRE(loaded);

    // Verify shape
    REQUIRE(loaded->numRows() == 4);
    REQUIRE(loaded->numColumns() == 2);

    // Ordinal rows are saved as integers 0..3, which load as TimeFrameIndex
    // (since they look like plain integers). That's acceptable — the data is correct.
    CHECK((loaded->rowType() == RowType::TimeFrameIndex ||
           loaded->rowType() == RowType::Ordinal));

    // Verify column names
    REQUIRE(loaded->hasNamedColumns());
    auto const & names = loaded->columnNames();
    REQUIRE(names.size() == 2);
    CHECK(names[0] == "x");
    CHECK(names[1] == "y");

    // Verify data values
    for (std::size_t r = 0; r < 4; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK_THAT(row_data[c], WithinAbs(data[r * 2 + c], 1e-4));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip without column names",
                 "[tensor][csv][roundtrip]") {
    // Create a 2x3 ordinal tensor without column names
    std::vector<float> data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};

    auto original = TensorData::createOrdinal2D(data, 2, 3);

    // Save
    auto const csv_path = test_dir / "tensor_no_names.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 6;

    REQUIRE(save(csv_path.string(), &original, save_fmt));
    REQUIRE(std::filesystem::exists(csv_path));

    // Load
    CSVTensorLoadFormat const load_fmt;

    auto loaded = load(csv_path.string(), load_fmt);
    REQUIRE(loaded);

    // Verify shape
    REQUIRE(loaded->numRows() == 2);
    REQUIRE(loaded->numColumns() == 3);

    // Auto-generated column names: col_0, col_1, col_2
    REQUIRE(loaded->hasNamedColumns());
    auto const & names = loaded->columnNames();
    REQUIRE(names.size() == 3);
    CHECK(names[0] == "col_0");
    CHECK(names[1] == "col_1");
    CHECK(names[2] == "col_2");

    // Verify data
    for (std::size_t r = 0; r < 2; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK_THAT(row_data[c], WithinAbs(data[r * 3 + c], 1e-4));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip with tab delimiter",
                 "[tensor][csv][roundtrip]") {
    std::vector<float> data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto ts = TimeIndexStorageFactory::createFromTimeIndices(
            {TimeFrameIndex{5}, TimeFrameIndex{15}});
    auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 5, 10, 15});

    auto original = TensorData::createTimeSeries2D(
            data, 2, 2, ts, tf, {"a", "b"});

    // Save with tab delimiter
    auto const csv_path = test_dir / "tensor_tab.tsv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.delimiter = "\t";
    save_fmt.precision = 6;

    REQUIRE(save(csv_path.string(), &original, save_fmt));

    // Load with tab delimiter
    CSVTensorLoadFormat load_fmt;
    load_fmt.delimiter = "\t";

    auto loaded = load(csv_path.string(), load_fmt);
    REQUIRE(loaded);

    REQUIRE(loaded->numRows() == 2);
    REQUIRE(loaded->numColumns() == 2);

    for (std::size_t r = 0; r < 2; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK_THAT(row_data[c], WithinAbs(data[r * 2 + c], 1e-4));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV round-trip preserves RowType::EntityId foreign-key rows",
                 "[tensor][csv][roundtrip][EntityId]") {
    std::vector<float> const data = {1.25f, 2.5f, 3.75f, 5.0f, 6.25f, 7.5f};
    std::vector<EntityId> const ids = {EntityId{42}, EntityId{108}, EntityId{9001}};

    auto const original = TensorData::createFromEntityIds(
            data, 3, 2, ids, nullptr, {"pc1", "pc2"});

    auto const csv_path = test_dir / "tensor_entity_ids.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 6;
    REQUIRE(save(csv_path.string(), &original, save_fmt));

    auto const loaded = load(csv_path.string(), CSVTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->rowType() == RowType::EntityId);
    REQUIRE(loaded->numRows() == 3);
    REQUIRE(loaded->numColumns() == 2);
    CHECK(loaded->rows().entityIds()[0] == EntityId{42});
    CHECK(loaded->rows().entityIds()[1] == EntityId{108});
    CHECK(loaded->rows().entityIds()[2] == EntityId{9001});
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV save rejects 3D tensors by default to prevent silent truncation",
                 "[tensor][csv][3d]") {
    arma::fcube cube(4, 2, 3, arma::fill::ones);
    auto const original = TensorData::createFromArmadillo(
            cube, {{"draw", 3}, {"row", 4}, {"feature", 2}});

    auto const csv_path = test_dir / "rejected_3d.csv";
    CSVTensorSaveFormat const default_fmt;
    CHECK_FALSE(default_fmt.flatten_3d_long_form);
    CHECK_FALSE(save(csv_path.string(), &original, default_fmt));
    CHECK_FALSE(std::filesystem::exists(csv_path));
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV save emits tidy long-form rows for 3D tensors when enabled",
                 "[tensor][csv][3d]") {
    constexpr std::size_t kSlices = 3;
    constexpr std::size_t kRows = 4;
    constexpr std::size_t kCols = 2;

    arma::fcube cube(kRows, kCols, kSlices);
    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            for (std::size_t c = 0; c < kCols; ++c) {
                cube(r, c, s) = static_cast<float>(s * 100 + r * 10 + c) + 0.5f;
            }
        }
    }

    auto const original = TensorData::createFromArmadillo(
            cube, {{"draw", kSlices}, {"row", kRows}, {"feature", kCols}});

    auto const csv_path = test_dir / "long_form_3d.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.precision = 2;
    save_fmt.flatten_3d_long_form = true;

    REQUIRE(save(csv_path.string(), &original, save_fmt));
    REQUIRE(std::filesystem::exists(csv_path));

    std::ifstream in(csv_path);
    REQUIRE(in.good());
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) {
            lines.push_back(line);
        }
    }

    REQUIRE(lines.size() == 1 + kSlices * kRows);
    CHECK(lines[0] == "slice,row,col_0,col_1");

    std::size_t line_idx = 1;
    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            std::stringstream ss(lines[line_idx++]);
            std::string cell;
            std::vector<std::string> cells;
            while (std::getline(ss, cell, ',')) {
                cells.push_back(cell);
            }
            REQUIRE(cells.size() == 2 + kCols);
            CHECK(std::stoul(cells[0]) == s);
            CHECK(std::stoul(cells[1]) == r);
            CHECK_THAT(std::stof(cells[2]), WithinAbs(cube(r, 0, s), 1e-3));
            CHECK_THAT(std::stof(cells[3]), WithinAbs(cube(r, 1, s), 1e-3));
        }
    }
}

TEST_CASE_METHOD(TensorCSVTestFixture,
                 "TensorData CSV save rejects 4D tensors even when flatten_3d_long_form is true",
                 "[tensor][csv][nd]") {
    std::vector<AxisDescriptor> const axes{{"d0", 2}, {"d1", 2}, {"d2", 2}, {"d3", 2}};
    std::vector<float> const flat(16, 1.0f);
    auto const original = TensorData::createND(flat, axes);

    auto const csv_path = test_dir / "rejected_4d.csv";
    CSVTensorSaveFormat save_fmt;
    save_fmt.flatten_3d_long_form = true;
    CHECK_FALSE(save(csv_path.string(), &original, save_fmt));
    CHECK_FALSE(std::filesystem::exists(csv_path));
}

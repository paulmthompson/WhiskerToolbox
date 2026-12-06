#include <catch2/catch_test_macros.hpp>

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/formats/CSV/digitaltimeseries/MultiColumnBinaryCSV.hpp"
#include "IO/formats/CSV/digitaltimeseries/MultiColumnBinaryCSV_Schema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"

#include <filesystem>
#include <fstream>

namespace {

// Helper to get the path to the test data file relative to the build directory
std::string getTestDataPath() {
    return "data/DigitalIntervals/jun_test.dat";
}

}// anonymous namespace


TEST_CASE("MultiColumnBinaryCSV - Get column names", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    std::string const test_file = getTestDataPath();

    // Skip test if file doesn't exist
    if (!std::filesystem::exists(test_file)) {
        SKIP("Test file not found: " << test_file);
    }

    auto columns = getColumnNames(test_file, 5, "\t");

    REQUIRE(!columns.empty());

    // The file has Time, v0, v1, v2, v3, y0, y1, y2, y3 columns
    // But actual data only has 5 columns (Time + 4 data columns)
    CHECK(columns.size() >= 5);

    // Check that Time is the first column
    if (!columns.empty()) {
        CHECK(columns[0] == "Time");
    }
}


TEST_CASE("MultiColumnBinaryCSV - Load intervals from real file", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    std::string const test_file = getTestDataPath();

    // Skip test if file doesn't exist
    if (!std::filesystem::exists(test_file)) {
        SKIP("Test file not found: " << test_file);
    }

    MultiColumnBinaryCSVLoaderOptions opts;
    opts.filepath = test_file;
    opts.header_lines_to_skip = 5;
    opts.data_column = 1;// v0 column (second column after Time)
    opts.delimiter = "\t";
    opts.binary_threshold = 0.5;

    auto result = load(opts);

    REQUIRE(result != nullptr);

    // v0 column is all 1s: one interval covering row indices [0, N-1]
    CHECK(result->size() >= 1);
    CHECK(result->getStoredInterval(0).start == TimeFrameIndex(0));
}


TEST_CASE("MultiColumnBinaryCSV - Load TimeFrame from real file", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    std::string const test_file = getTestDataPath();

    // Skip test if file doesn't exist
    if (!std::filesystem::exists(test_file)) {
        SKIP("Test file not found: " << test_file);
    }

    SECTION("With sampling rate") {
        MultiColumnBinaryCSVTimeFrameOptions opts;
        opts.filepath = test_file;
        opts.header_lines_to_skip = 5;
        opts.time_column = 0;
        opts.delimiter = "\t";
        opts.sampling_rate = 14000.0;// 14kHz

        auto result = load(opts);

        REQUIRE(result != nullptr);

        // Should have loaded multiple time values
        CHECK(result->getTotalFrameCount() > 0);

        // First time value should be 0 (0.0 * 14000)
        CHECK(result->getTimeAtIndex(TimeFrameIndex(0)) == ClockTicks(0));
    }

    SECTION("Check time progression") {
        MultiColumnBinaryCSVTimeFrameOptions opts;
        opts.filepath = test_file;
        opts.header_lines_to_skip = 5;
        opts.time_column = 0;
        opts.delimiter = "\t";
        opts.sampling_rate = 1000.0;// 1kHz for easier values

        auto result = load(opts);

        REQUIRE(result != nullptr);

        if (result->getTotalFrameCount() >= 2) {
            // Time values should be increasing
            ClockTicks time0 = result->getTimeAtIndex(TimeFrameIndex(0));
            ClockTicks time1 = result->getTimeAtIndex(TimeFrameIndex(1));
            CHECK(time1 >= time0);
        }
    }
}


TEST_CASE("MultiColumnBinaryCSV - Zero column (no intervals)", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    std::string const test_file = getTestDataPath();

    // Skip test if file doesn't exist
    if (!std::filesystem::exists(test_file)) {
        SKIP("Test file not found: " << test_file);
    }

    MultiColumnBinaryCSVLoaderOptions opts;
    opts.filepath = test_file;
    opts.header_lines_to_skip = 5;
    opts.data_column = 2;// v1 column (should be all zeros)
    opts.delimiter = "\t";
    opts.binary_threshold = 0.5;

    auto result = load(opts);

    REQUIRE(result != nullptr);

    // v1 column is all 0s: no intervals stored
    CHECK(result->size() == 0);
}


TEST_CASE("MultiColumnBinaryCSV - Options defaults", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    MultiColumnBinaryCSVLoaderOptions opts;
    opts.filepath = "test.dat";

    CHECK(opts.header_lines_to_skip == 5);
    CHECK(opts.time_column == 0);
    CHECK(opts.data_column == 1);
    CHECK(opts.delimiter == "\t");
    CHECK(opts.sampling_rate == 0.0);
    CHECK(opts.binary_threshold == 0.5);
    CHECK_FALSE(validate(opts).has_value());
}


TEST_CASE("MultiColumnBinaryCSV - TimeFrame options defaults", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    MultiColumnBinaryCSVTimeFrameOptions opts;
    opts.filepath = "test.dat";

    CHECK(opts.header_lines_to_skip == 5);
    CHECK(opts.time_column == 0);
    CHECK(opts.delimiter == "\t");
    CHECK(opts.sampling_rate == 1.0);
    CHECK_FALSE(validate(opts).has_value());
}

TEST_CASE("MultiColumnBinaryCSV - Schema annotations", "[DataManager][DigitalInterval][MultiColumnBinary]") {
    SECTION("Loader format schema") {
        auto const schema = getMultiColumnBinaryCSVLoaderSchema();
        REQUIRE(schema.fields.size() == 6);
        CHECK(schema.field("filepath") == nullptr);
        for (auto const & field: schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
            CHECK_FALSE(field.is_optional);
        }
        auto const * delim = schema.field("delimiter");
        REQUIRE(delim != nullptr);
        CHECK(delim->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    }

    SECTION("TimeFrame format schema") {
        auto const schema = getMultiColumnBinaryCSVTimeFrameSchema();
        REQUIRE(schema.fields.size() == 4);
        CHECK(schema.field("filepath") == nullptr);
        for (auto const & field: schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
            CHECK_FALSE(field.is_optional);
        }
        auto const * sr = schema.field("sampling_rate");
        REQUIRE(sr != nullptr);
        CHECK(sr->min_value == std::optional<double>{0.0});
    }
}

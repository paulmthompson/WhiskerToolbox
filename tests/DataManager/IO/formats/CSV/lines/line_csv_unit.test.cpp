/**
 * @file line_csv_unit.test.cpp
 * @brief Unit tests for Line CSV save/load round-trip
 *
 * Tests deterministic round-trips for both single-file and multi-file
 * CSV line data formats with known data.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "IO/formats/CSV/lines/Line_Data_CSV.hpp"
#include "Lines/Line_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <filesystem>
#include <memory>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

/// Helper to verify two Line2D objects match within tolerance
void verifyLineMatch(Line2D const & expected, Line2D const & actual, float tolerance = 0.01f) {
    REQUIRE(actual.size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        REQUIRE_THAT(actual[i].x, WithinAbs(expected[i].x, tolerance));
        REQUIRE_THAT(actual[i].y, WithinAbs(expected[i].y, tolerance));
    }
}

std::map<TimeFrameIndex, std::vector<Line2D>> to_map(std::vector<std::pair<TimeFrameIndex, Line2D>> const & vec) {
    std::map<TimeFrameIndex, std::vector<Line2D>> m;
    for (auto const & [t, l]: vec) {
        m[t].push_back(l);
    }
    return m;
}

}// namespace

TEST_CASE("DM - IO - LineData CSV Unit - Single file round-trip", "[LineData][CSV][IO][unit]") {

    auto const test_dir = std::filesystem::temp_directory_path() / "line_csv_unit_single";
    std::filesystem::create_directories(test_dir);

    SECTION("Single point line") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(5)].push_back(Line2D{{10.5f, 20.3f}});

        LineData const line_data(input);

        CSVSingleFileLineSaverOptions save_opts;
        save_opts.filename = "single_point.csv";
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 2;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVSingleFileLineLoaderOptions load_opts;
        load_opts.filepath = (test_dir / "single_point.csv").string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 1);
        REQUIRE(loaded.count(TimeFrameIndex(5)) == 1);
        REQUIRE(loaded[TimeFrameIndex(5)].size() == 1);
        verifyLineMatch(input[TimeFrameIndex(5)][0], loaded[TimeFrameIndex(5)][0]);
    }

    SECTION("Multiple points per line") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        Line2D const line = {{1.0f, 2.0f}, {3.0f, 4.0f}, {5.0f, 6.0f}, {7.0f, 8.0f}};
        input[TimeFrameIndex(0)].push_back(line);

        LineData const line_data(input);

        CSVSingleFileLineSaverOptions save_opts;
        save_opts.filename = "multi_points.csv";
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 1;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVSingleFileLineLoaderOptions load_opts;
        load_opts.filepath = (test_dir / "multi_points.csv").string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 1);
        REQUIRE(loaded[TimeFrameIndex(0)].size() == 1);
        verifyLineMatch(line, loaded[TimeFrameIndex(0)][0]);
    }

    SECTION("Multiple frames with multiple lines") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(0)].push_back(Line2D{{10.0f, 20.0f}, {30.0f, 40.0f}});
        input[TimeFrameIndex(0)].push_back(Line2D{{100.0f, 200.0f}, {300.0f, 400.0f}});
        input[TimeFrameIndex(5)].push_back(Line2D{{-1.5f, -2.5f}, {-3.5f, -4.5f}, {-5.5f, -6.5f}});

        LineData const line_data(input);

        CSVSingleFileLineSaverOptions save_opts;
        save_opts.filename = "multi_frame.csv";
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 1;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVSingleFileLineLoaderOptions load_opts;
        load_opts.filepath = (test_dir / "multi_frame.csv").string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 2);
        REQUIRE(loaded[TimeFrameIndex(0)].size() == 2);
        REQUIRE(loaded[TimeFrameIndex(5)].size() == 1);

        verifyLineMatch(input[TimeFrameIndex(0)][0], loaded[TimeFrameIndex(0)][0]);
        verifyLineMatch(input[TimeFrameIndex(0)][1], loaded[TimeFrameIndex(0)][1]);
        verifyLineMatch(input[TimeFrameIndex(5)][0], loaded[TimeFrameIndex(5)][0]);
    }

    SECTION("Empty LineData") {
        std::map<TimeFrameIndex, std::vector<Line2D>> const input;
        LineData const line_data(input);

        CSVSingleFileLineSaverOptions save_opts;
        save_opts.filename = "empty.csv";
        save_opts.parent_dir = test_dir.string();

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVSingleFileLineLoaderOptions load_opts;
        load_opts.filepath = (test_dir / "empty.csv").string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.empty());
    }

    SECTION("Negative coordinates") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(1)].push_back(Line2D{{-100.5f, -200.3f}, {-0.1f, -0.2f}});

        LineData const line_data(input);

        CSVSingleFileLineSaverOptions save_opts;
        save_opts.filename = "negative.csv";
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 2;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVSingleFileLineLoaderOptions load_opts;
        load_opts.filepath = (test_dir / "negative.csv").string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 1);
        verifyLineMatch(input[TimeFrameIndex(1)][0], loaded[TimeFrameIndex(1)][0]);
    }

    // Cleanup
    std::filesystem::remove_all(test_dir);
}

TEST_CASE("DM - IO - LineData CSV Unit - Multi file round-trip", "[LineData][CSV][IO][unit]") {

    auto const test_dir = std::filesystem::temp_directory_path() / "line_csv_unit_multi";
    std::filesystem::remove_all(test_dir);
    std::filesystem::create_directories(test_dir);

    SECTION("Single frame single line") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(42)].push_back(Line2D{{1.0f, 2.0f}, {3.0f, 4.0f}});

        LineData const line_data(input);

        CSVMultiFileLineSaverOptions save_opts;
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 2;
        save_opts.overwrite_existing = true;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        // Verify file was created
        REQUIRE(std::filesystem::exists(test_dir / "0000042.csv"));

        CSVMultiFileLineLoaderOptions load_opts;
        load_opts.parent_dir = test_dir.string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 1);
        REQUIRE(loaded.count(TimeFrameIndex(42)) == 1);
        REQUIRE(loaded[TimeFrameIndex(42)].size() == 1);
        verifyLineMatch(input[TimeFrameIndex(42)][0], loaded[TimeFrameIndex(42)][0]);
    }

    SECTION("Multiple frames") {
        // Clear directory for this section
        std::filesystem::remove_all(test_dir);
        std::filesystem::create_directories(test_dir);

        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(0)].push_back(Line2D{{10.0f, 20.0f}, {30.0f, 40.0f}});
        input[TimeFrameIndex(100)].push_back(Line2D{{-5.0f, -10.0f}, {-15.0f, -20.0f}, {-25.0f, -30.0f}});

        LineData const line_data(input);

        CSVMultiFileLineSaverOptions save_opts;
        save_opts.parent_dir = test_dir.string();
        save_opts.precision = 1;
        save_opts.overwrite_existing = true;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        REQUIRE(std::filesystem::exists(test_dir / "0000000.csv"));
        REQUIRE(std::filesystem::exists(test_dir / "0000100.csv"));

        CSVMultiFileLineLoaderOptions load_opts;
        load_opts.parent_dir = test_dir.string();

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 2);
        verifyLineMatch(input[TimeFrameIndex(0)][0], loaded[TimeFrameIndex(0)][0]);
        verifyLineMatch(input[TimeFrameIndex(100)][0], loaded[TimeFrameIndex(100)][0]);
    }

    SECTION("No-header mode") {
        std::filesystem::remove_all(test_dir);
        std::filesystem::create_directories(test_dir);

        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(7)].push_back(Line2D{{1.5f, 2.5f}, {3.5f, 4.5f}});

        LineData const line_data(input);

        CSVMultiFileLineSaverOptions save_opts;
        save_opts.parent_dir = test_dir.string();
        save_opts.save_header = false;
        save_opts.precision = 1;
        save_opts.overwrite_existing = true;

        bool const ok = save(&line_data, save_opts);
        REQUIRE(ok);

        CSVMultiFileLineLoaderOptions load_opts;
        load_opts.parent_dir = test_dir.string();
        load_opts.has_header = false;

        auto loaded = to_map(load(load_opts));
        REQUIRE(loaded.size() == 1);
        verifyLineMatch(input[TimeFrameIndex(7)][0], loaded[TimeFrameIndex(7)][0]);
    }

    SECTION("Path-free Format structs single-file and multi-file CRLF round-trip") {
        std::filesystem::remove_all(test_dir);
        std::filesystem::create_directories(test_dir);

        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex(4)].push_back(Line2D{{2.25f, 3.75f}, {4.5f, 5.5f}});
        input[TimeFrameIndex(19)].push_back(Line2D{{-1.0f, 9.0f}, {0.5f, -2.5f}});
        LineData const line_data(input);

        // Single-file Format round-trip
        auto const single_path = (test_dir / "fmt_single.csv").string();
        CSVSingleFileLineSaveFormat single_save;
        single_save.delimiter = ";";
        single_save.line_delim = "\r\n";
        single_save.has_header = true;
        single_save.precision = 3;
        REQUIRE(save(single_path, &line_data, single_save));

        CSVSingleFileLineLoadFormat single_load;
        single_load.delimiter = ",";
        single_load.coordinate_delimiter = ";";
        single_load.has_header = true;
        auto single_loaded = to_map(load(single_path, single_load));
        REQUIRE(single_loaded.size() == 2);
        verifyLineMatch(input[TimeFrameIndex(4)][0], single_loaded[TimeFrameIndex(4)][0]);
        verifyLineMatch(input[TimeFrameIndex(19)][0], single_loaded[TimeFrameIndex(19)][0]);

        // Multi-file Format round-trip
        auto const multi_dir = (test_dir / "fmt_multi").string();
        CSVMultiFileLineSaveFormat multi_save;
        multi_save.delimiter = "\t";
        multi_save.line_delim = "\r\n";
        multi_save.has_header = true;
        multi_save.header = "X\tY";
        multi_save.precision = 3;
        multi_save.frame_id_padding = 6;
        multi_save.overwrite_existing = true;
        REQUIRE(save(multi_dir, &line_data, multi_save));

        CSVMultiFileLineLoadFormat multi_load;
        multi_load.delimiter = "\t";
        multi_load.x_column = 0;
        multi_load.y_column = 1;
        multi_load.has_header = true;
        auto multi_loaded = to_map(load(multi_dir, multi_load));
        REQUIRE(multi_loaded.size() == 2);
        verifyLineMatch(input[TimeFrameIndex(4)][0], multi_loaded[TimeFrameIndex(4)][0]);
        verifyLineMatch(input[TimeFrameIndex(19)][0], multi_loaded[TimeFrameIndex(19)][0]);
    }

    // Cleanup
    std::filesystem::remove_all(test_dir);
}

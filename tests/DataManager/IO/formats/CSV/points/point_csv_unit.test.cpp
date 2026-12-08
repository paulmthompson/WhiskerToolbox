/**
 * @file point_csv_unit.test.cpp
 * @brief Unit tests for Point CSV/DLC loading functions
 * 
 * Tests the underlying loader functions directly:
 * - load_dlc_csv() with DLCPointLoadFormat
 * - load_multiple_PointData_from_dlc() JSON interface
 * - Error handling for edge cases
 * 
 * These tests use the actual dlc_test.csv fixture file to verify
 * correct parsing of real DeepLabCut output format.
 * 
 * For integration tests through DataManager JSON config, see
 * point_csv_integration.test.cpp
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "IO/formats/CSV/points/Point_Data_CSV.hpp"
#include "Points/Point_Data.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>

/**
 * @brief Test fixture for DLC CSV unit tests
 * 
 * Uses the actual dlc_test.csv fixture file which contains real
 * DeepLabCut output format with 10 bodyparts and 5 frames.
 */
class DLCPointCSVUnitTestFixture {
public:
    DLCPointCSVUnitTestFixture() {
        // Create temporary test directory
        test_dir = std::filesystem::temp_directory_path() / "dlc_point_csv_unit_test";
        std::filesystem::create_directories(test_dir);

        // Copy test file to temporary location for testing
        test_csv_path = test_dir / "dlc_test.csv";
        original_csv_path = std::filesystem::path(__FILE__).parent_path() / "../../../../data/Points/dlc_test.csv";

        if (std::filesystem::exists(original_csv_path)) {
            std::filesystem::copy_file(original_csv_path, test_csv_path,
                                       std::filesystem::copy_options::overwrite_existing);
        }
    }

    ~DLCPointCSVUnitTestFixture() {
        // Cleanup
        if (std::filesystem::exists(test_dir)) {
            std::filesystem::remove_all(test_dir);
        }
    }

protected:
    std::filesystem::path test_dir;
    std::filesystem::path test_csv_path;
    std::filesystem::path original_csv_path;

    // Expected bodyparts from the dlc_test.csv fixture file
    [[nodiscard]] static std::vector<std::string> getExpectedBodyparts() {
        return {"wp_post_left", "wp_cent_left", "wp_ant_left", "nose_left", "nose_tip",
                "nose_right", "wp_ant_right", "wp_cent_right", "wp_p_right", "cuetip"};
    }
};

//=============================================================================
// Unit Tests: load_dlc_csv() function
//=============================================================================

TEST_CASE_METHOD(DLCPointCSVUnitTestFixture,
                 "load_dlc_csv - Direct loader function",
                 "[DLC][CSV][Points][unit]") {

    REQUIRE(std::filesystem::exists(test_csv_path));

    SECTION("Load valid DLC CSV with no filtering") {
        DLCPointLoadFormat fmt;
        fmt.likelihood_threshold = 0.0f;

        auto result = load_dlc_csv(test_csv_path.string(), fmt);

        auto expected_bodyparts = getExpectedBodyparts();
        REQUIRE(result.size() == expected_bodyparts.size());

        for (auto const & bodypart: expected_bodyparts) {
            REQUIRE(std::find_if(result.begin(), result.end(), [&bodypart](auto const & p) { return p.first == bodypart; }) != result.end());
        }

        // Check that each bodypart has 5 frames of data (frames 0-4)
        for (auto const & [bodypart, points]: result) {
            REQUIRE(points.size() == 5);

            // Verify frame indices
            for (int i = 0; i < 5; ++i) {
                REQUIRE(std::find_if(points.begin(), points.end(), [i](auto const & p) { return p.first == TimeFrameIndex(i); }) != points.end());
            }
        }
    }

    SECTION("Load with high likelihood threshold filters bodyparts") {
        DLCPointLoadFormat fmt;
        fmt.likelihood_threshold = 0.9f;// High threshold

        auto result = load_dlc_csv(test_csv_path.string(), fmt);

        // With 0.9 threshold, wp_post_left, wp_p_right, and cuetip should be filtered
        // wp_post_left: all frames ~0.0003 (well below 0.9)
        // wp_p_right: all frames 0.65-0.74 (below 0.9)
        // cuetip: all frames ~0.0015 (well below 0.9)
        auto expected_bodyparts = getExpectedBodyparts();

        // Should filter 3 bodyparts, leaving 7
        REQUIRE(result.size() == expected_bodyparts.size() - 3);

        // Verify filtered bodyparts are not present
        auto it_post = std::find_if(result.begin(), result.end(), [](auto const & p) { return p.first == "wp_post_left"; });
        REQUIRE(it_post == result.end());
        auto it_cue = std::find_if(result.begin(), result.end(), [](auto const & p) { return p.first == "cuetip"; });
        REQUIRE(it_cue == result.end());
        auto it_p_right = std::find_if(result.begin(), result.end(), [](auto const & p) { return p.first == "wp_p_right"; });
        REQUIRE(it_p_right == result.end());

        // wp_cent_left should be present but with only 1 point (frame 1 has likelihood 0.911 > 0.9)
        auto it_cent = std::find_if(result.begin(), result.end(), [](auto const & p) { return p.first == "wp_cent_left"; });
        REQUIRE(it_cent != result.end());
        REQUIRE(it_cent->second.size() == 1);
    }

    SECTION("Verify specific point coordinates from fixture") {
        DLCPointLoadFormat fmt;
        fmt.likelihood_threshold = 0.0f;

        auto result = load_dlc_csv(test_csv_path.string(), fmt);

        // Verify nose_tip at frame 0 has expected coordinates
        auto it_nose = std::find_if(result.begin(), result.end(), [](auto const & p) { return p.first == "nose_tip"; });
        REQUIRE(it_nose != result.end());
        auto & nose_tip_points = it_nose->second;

        auto it = std::find_if(nose_tip_points.begin(), nose_tip_points.end(), [](auto const & p) { return p.first == TimeFrameIndex(0); });
        REQUIRE(it != nose_tip_points.end());

        auto & point = it->second;
        REQUIRE(point.x == Catch::Approx(363.8144531f).margin(0.1f));
        REQUIRE(point.y == Catch::Approx(272.2839661f).margin(0.1f));
    }
}

//=============================================================================
// Unit Tests: load_multiple_PointData_from_dlc() JSON interface
//=============================================================================

TEST_CASE_METHOD(DLCPointCSVUnitTestFixture,
                 "load_multiple_PointData_from_dlc - JSON interface",
                 "[DLC][CSV][Points][JSON][unit]") {

    REQUIRE(std::filesystem::exists(test_csv_path));

    SECTION("Load all bodyparts with zero threshold") {
        nlohmann::json const config = nlohmann::json::parse(R"({
            "format": "dlc_csv",
            "frame_column": 0,
            "likelihood_threshold": 0.0
        })");

        auto result = load_multiple_PointData_from_dlc(test_csv_path.string(), config);

        // Check that we got PointData objects for all bodyparts
        auto expected_bodyparts = getExpectedBodyparts();
        REQUIRE(result.size() == expected_bodyparts.size());

        for (auto const & bodypart: expected_bodyparts) {
            REQUIRE(result.find(bodypart) != result.end());
            REQUIRE(result.at(bodypart) != nullptr);
        }
    }

    SECTION("Returns shared_ptr<PointData> objects") {
        nlohmann::json const config = nlohmann::json::parse(R"({
            "format": "dlc_csv",
            "likelihood_threshold": 0.0
        })");

        auto result = load_multiple_PointData_from_dlc(test_csv_path.string(), config);

        for (auto const & [bodypart, point_data]: result) {
            REQUIRE(point_data != nullptr);
            REQUIRE(point_data->getTimeCount() == 5);
        }
    }
}

//=============================================================================
// Unit Tests: Error handling
//=============================================================================

TEST_CASE_METHOD(DLCPointCSVUnitTestFixture,
                 "DLC CSV loader - Error handling",
                 "[DLC][CSV][Points][error][unit]") {

    SECTION("Missing file returns empty result") {
        DLCPointLoadFormat fmt;

        auto result = load_dlc_csv("non_existent_file.csv", fmt);
        REQUIRE(result.empty());
    }

    SECTION("JSON loader handles missing file") {
        nlohmann::json const config = nlohmann::json::parse(R"({
            "format": "dlc_csv",
            "likelihood_threshold": 0.0
        })");

        auto result = load_multiple_PointData_from_dlc("non_existent_file.csv", config);
        REQUIRE(result.empty());
    }

    SECTION("JSON loader works with minimal config (uses defaults)") {
        REQUIRE(std::filesystem::exists(test_csv_path));

        nlohmann::json const config = nlohmann::json::parse(R"({
            "format": "dlc_csv"
        })");

        // Should work with default values
        auto result = load_multiple_PointData_from_dlc(test_csv_path.string(), config);

        auto expected_bodyparts = getExpectedBodyparts();
        REQUIRE(result.size() == expected_bodyparts.size());
    }
}

//=============================================================================
// Unit Tests: Simple CSV loader (non-DLC)
//=============================================================================

TEST_CASE("Simple CSV Point loader - Unit tests", "[CSV][Points][unit]") {

    // Create temporary test file
    auto temp_dir = std::filesystem::temp_directory_path() / "simple_point_csv_unit_test";
    std::filesystem::create_directories(temp_dir);
    auto csv_path = temp_dir / "simple_points.csv";

    // Write test CSV
    {
        std::ofstream file(csv_path);
        file << "0 100.5 200.5\n";
        file << "1 101.0 201.0\n";
        file << "2 102.5 202.5\n";
    }

    SECTION("Load simple space-delimited CSV") {
        CSVPointLoadFormat fmt;
        fmt.frame_column = 0;
        fmt.x_column = 1;
        fmt.y_column = 2;
        fmt.delimiter = " ";

        auto result = load(csv_path.string(), fmt);

        REQUIRE(result.size() == 3);
        REQUIRE(result.find(TimeFrameIndex(0)) != result.end());
        REQUIRE(result.find(TimeFrameIndex(1)) != result.end());
        REQUIRE(result.find(TimeFrameIndex(2)) != result.end());

        REQUIRE(result.at(TimeFrameIndex(0)).x == Catch::Approx(100.5f));
        REQUIRE(result.at(TimeFrameIndex(0)).y == Catch::Approx(200.5f));
    }

    // Cleanup
    std::filesystem::remove_all(temp_dir);
}

//=============================================================================
// Unit Tests: CSV PointData Round-Trip (save → load → compare)
//=============================================================================

TEST_CASE("CSV Point save-load round-trip - deterministic", "[CSV][Points][roundtrip][unit]") {

    auto const temp_dir = std::filesystem::temp_directory_path() / "csv_point_roundtrip_unit";
    std::filesystem::create_directories(temp_dir);

    SECTION("Single point round-trips exactly") {
        std::map<TimeFrameIndex, Point2D<float>> input = {
                {TimeFrameIndex(0), {100.5F, 200.5F}},
        };
        PointData const point_data(input);

        auto const filepath = (temp_dir / "single.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";
        save_fmt.has_header = true;
        save_fmt.header = "frame,x,y";

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 1);
        REQUIRE(loaded.at(TimeFrameIndex(0)).x == Catch::Approx(100.5F));
        REQUIRE(loaded.at(TimeFrameIndex(0)).y == Catch::Approx(200.5F));
    }

    SECTION("Multiple points round-trip") {
        std::map<TimeFrameIndex, Point2D<float>> input = {
                {TimeFrameIndex(0), {10.0F, 20.0F}},
                {TimeFrameIndex(5), {30.5F, 40.5F}},
                {TimeFrameIndex(10), {50.25F, 60.75F}},
        };
        PointData const point_data(input);

        auto const filepath = (temp_dir / "multiple.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 3);

        for (auto const & [frame, orig]: input) {
            auto const it = loaded.find(frame);
            REQUIRE(it != loaded.end());
            REQUIRE(it->second.x == Catch::Approx(orig.x));
            REQUIRE(it->second.y == Catch::Approx(orig.y));
        }
    }

    SECTION("Empty PointData saves and loads as empty") {
        PointData const point_data;

        auto const filepath = (temp_dir / "empty.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";
        save_fmt.has_header = true;
        save_fmt.header = "frame,x,y";

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.empty());
    }

    SECTION("Negative coordinates round-trip") {
        std::map<TimeFrameIndex, Point2D<float>> input = {
                {TimeFrameIndex(1), {-50.5F, -100.25F}},
                {TimeFrameIndex(2), {0.0F, -0.0F}},
                {TimeFrameIndex(3), {-1.0F, 999.5F}},
        };
        PointData const point_data(input);

        auto const filepath = (temp_dir / "negative.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 3);
        REQUIRE(loaded.at(TimeFrameIndex(1)).x == Catch::Approx(-50.5F));
        REQUIRE(loaded.at(TimeFrameIndex(1)).y == Catch::Approx(-100.25F));
        REQUIRE(loaded.at(TimeFrameIndex(3)).y == Catch::Approx(999.5F));
    }

    SECTION("Space-delimited round-trip") {
        std::map<TimeFrameIndex, Point2D<float>> input = {
                {TimeFrameIndex(100), {1.5F, 2.5F}},
                {TimeFrameIndex(200), {3.5F, 4.5F}},
        };
        PointData const point_data(input);

        auto const filepath = (temp_dir / "space.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = " ";
        save_fmt.has_header = false;

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = " ";

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 2);
        REQUIRE(loaded.at(TimeFrameIndex(100)).x == Catch::Approx(1.5F));
        REQUIRE(loaded.at(TimeFrameIndex(200)).y == Catch::Approx(4.5F));
    }

    std::filesystem::remove_all(temp_dir);
}

//=============================================================================
// Unit Tests: NaN coordinate handling
//=============================================================================

TEST_CASE("Simple CSV Point loader - NaN coordinate values", "[CSV][Points][unit][nan]") {

    auto const temp_dir = std::filesystem::temp_directory_path() / "nan_point_csv_unit_test";
    std::filesystem::create_directories(temp_dir);
    auto const csv_path = temp_dir / "nan_points.csv";

    // Write CSV with mix of NaN and valid coordinates (matches real tracking output)
    {
        std::ofstream file(csv_path);
        file << "Frame,X,Y,Probability\n";
        file << "0,nan,nan,1.0\n";
        file << "1,nan,nan,1.0\n";
        file << "2,100.5,200.5,0.99\n";
        file << "3,nan,nan,1.0\n";
    }

    CSVPointLoadFormat fmt;
    fmt.frame_column = 0;
    fmt.x_column = 1;
    fmt.y_column = 2;
    fmt.delimiter = ",";

    SECTION("Default (Skip): NaN rows are excluded, only valid rows loaded") {
        auto const result = load(csv_path.string(), fmt);

        // Frames 0, 1, 3 have NaN coordinates and are skipped by default
        REQUIRE(result.size() == 1);
        REQUIRE(result.find(TimeFrameIndex(2)) != result.end());
    }

    SECTION("Default (Skip): valid row retains correct coordinates") {
        auto const result = load(csv_path.string(), fmt);

        REQUIRE(result.at(TimeFrameIndex(2)).x == Catch::Approx(100.5F));
        REQUIRE(result.at(TimeFrameIndex(2)).y == Catch::Approx(200.5F));
    }

    SECTION("Include: all data rows (including NaN) are loaded — header row is skipped") {
        CSVPointLoadFormat include_fmt = fmt;
        include_fmt.nan_handling = NaNHandling::Include;

        auto const result = load(csv_path.string(), include_fmt);

        // Header row is skipped; all 4 data rows are present
        REQUIRE(result.size() == 4);
    }

    SECTION("Include: NaN rows have NaN x/y coordinates") {
        CSVPointLoadFormat include_fmt = fmt;
        include_fmt.nan_handling = NaNHandling::Include;

        auto const result = load(csv_path.string(), include_fmt);

        REQUIRE(std::isnan(result.at(TimeFrameIndex(0)).x));
        REQUIRE(std::isnan(result.at(TimeFrameIndex(0)).y));
        REQUIRE(std::isnan(result.at(TimeFrameIndex(1)).x));
        REQUIRE(std::isnan(result.at(TimeFrameIndex(3)).x));
    }

    SECTION("Include: valid row retains correct coordinates") {
        CSVPointLoadFormat include_fmt = fmt;
        include_fmt.nan_handling = NaNHandling::Include;

        auto const result = load(csv_path.string(), include_fmt);

        REQUIRE(result.at(TimeFrameIndex(2)).x == Catch::Approx(100.5F));
        REQUIRE(result.at(TimeFrameIndex(2)).y == Catch::Approx(200.5F));
    }

    SECTION("Default (Skip): all-NaN CSV loads without exception and returns empty") {
        auto const all_nan_path = temp_dir / "all_nan.csv";
        {
            std::ofstream file(all_nan_path);
            file << "Frame,X,Y,Probability\n";
            for (int i = 0; i < 24; ++i) {
                file << i << ",nan,nan,1.0\n";
            }
        }

        CSVPointLoadFormat nan_fmt = fmt;

        REQUIRE_NOTHROW(load(all_nan_path.string(), nan_fmt));
        auto const result = load(all_nan_path.string(), nan_fmt);
        REQUIRE(result.empty());
    }

    SECTION("Include: all-NaN CSV loads all rows without exception") {
        auto const all_nan_path = temp_dir / "all_nan_include.csv";
        {
            std::ofstream file(all_nan_path);
            file << "Frame,X,Y,Probability\n";
            for (int i = 0; i < 24; ++i) {
                file << i << ",nan,nan,1.0\n";
            }
        }

        CSVPointLoadFormat nan_fmt = fmt;
        nan_fmt.nan_handling = NaNHandling::Include;

        REQUIRE_NOTHROW(load(all_nan_path.string(), nan_fmt));
        auto const result = load(all_nan_path.string(), nan_fmt);
        REQUIRE(result.size() == 24);
    }

    std::filesystem::remove_all(temp_dir);
}

//=============================================================================
// Unit Tests: NaN handling for save()
//=============================================================================

TEST_CASE("CSV Point saver - NaN coordinate handling", "[CSV][Points][unit][nan]") {

    auto const temp_dir = std::filesystem::temp_directory_path() / "nan_point_saver_unit_test";
    std::filesystem::create_directories(temp_dir);

    // PointData with a mix of valid and NaN coordinates
    std::map<TimeFrameIndex, Point2D<float>> input = {
            {TimeFrameIndex(0), {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()}},
            {TimeFrameIndex(1), {10.0F, 20.0F}},
            {TimeFrameIndex(2), {std::numeric_limits<float>::quiet_NaN(), 50.0F}},
            {TimeFrameIndex(3), {30.0F, 40.0F}},
    };
    PointData const point_data(input);

    SECTION("Default (Skip): NaN rows are omitted from the output file") {
        auto const filepath = (temp_dir / "nan_skip.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";
        load_fmt.nan_handling = NaNHandling::Include;// Load everything to inspect raw file contents

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 2);
        REQUIRE(loaded.find(TimeFrameIndex(1)) != loaded.end());
        REQUIRE(loaded.find(TimeFrameIndex(3)) != loaded.end());
        REQUIRE(loaded.find(TimeFrameIndex(0)) == loaded.end());
        REQUIRE(loaded.find(TimeFrameIndex(2)) == loaded.end());
    }

    SECTION("Include: NaN rows written as 'nan' entries and round-trip correctly") {
        auto const filepath = (temp_dir / "nan_include.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";
        save_fmt.nan_handling = NaNHandling::Include;

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";
        load_fmt.nan_handling = NaNHandling::Include;

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 4);
        REQUIRE(std::isnan(loaded.at(TimeFrameIndex(0)).x));
        REQUIRE(std::isnan(loaded.at(TimeFrameIndex(0)).y));
        REQUIRE(loaded.at(TimeFrameIndex(1)).x == Catch::Approx(10.0F));
        REQUIRE(std::isnan(loaded.at(TimeFrameIndex(2)).x));
        REQUIRE(loaded.at(TimeFrameIndex(3)).y == Catch::Approx(40.0F));
    }

    SECTION("Default (Skip): round-trip skips NaN on both ends") {
        auto const filepath = (temp_dir / "nan_skip_rt.csv").string();
        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = ",";
        // nan_handling defaults to Skip

        REQUIRE(save(filepath, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.frame_column = 0;
        load_fmt.x_column = 1;
        load_fmt.y_column = 2;
        load_fmt.delimiter = ",";
        // nan_handling defaults to Skip

        auto const loaded = load(filepath, load_fmt);
        REQUIRE(loaded.size() == 2);
        REQUIRE(loaded.at(TimeFrameIndex(1)).x == Catch::Approx(10.0F));
        REQUIRE(loaded.at(TimeFrameIndex(3)).y == Catch::Approx(40.0F));
    }

    SECTION("Path-free Format structs CRLF round-trip with NaN Include") {
        auto const fmt_path = (temp_dir / "nan_include_fmt.csv").string();

        CSVPointSaveFormat save_fmt;
        save_fmt.delimiter = "\t";
        save_fmt.line_delim = "\r\n";
        save_fmt.has_header = true;
        save_fmt.header = "frame\tx\ty";
        save_fmt.nan_handling = NaNHandling::Include;
        REQUIRE(save(fmt_path, &point_data, save_fmt));

        CSVPointLoadFormat load_fmt;
        load_fmt.delimiter = "\t";
        load_fmt.nan_handling = NaNHandling::Include;
        auto const loaded = load(fmt_path, load_fmt);
        REQUIRE(loaded.size() == 4);
        REQUIRE(std::isnan(loaded.at(TimeFrameIndex(0)).x));
        REQUIRE(loaded.at(TimeFrameIndex(1)).x == Catch::Approx(10.0F));
        REQUIRE(loaded.at(TimeFrameIndex(3)).y == Catch::Approx(40.0F));
    }

    std::filesystem::remove_all(temp_dir);
}

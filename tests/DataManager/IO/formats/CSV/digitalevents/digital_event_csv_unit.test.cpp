/**
 * @file digital_event_csv_unit.test.cpp
 * @brief Unit tests for DigitalEventSeries CSV save/load round-trip via direct function calls
 *
 * Tests include:
 * 1. Single event round-trip
 * 2. Multiple events round-trip
 * 3. Empty data (no events) save returns true
 * 4. Large event times round-trip
 * 5. Space-delimited round-trip
 */

#include <catch2/catch_test_macros.hpp>

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "IO/formats/CSV/digitaltimeseries/Digital_Event_Series_CSV.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

class DigitalEventCSVUnitTestFixture {
public:
    DigitalEventCSVUnitTestFixture() {
        test_dir = std::filesystem::current_path() / "test_event_csv_unit_output";
        std::filesystem::create_directories(test_dir);
        csv_filename = "test_events.csv";
        csv_filepath = test_dir / csv_filename;
    }

    ~DigitalEventCSVUnitTestFixture() {
        cleanup();
    }

protected:
    void cleanup() {
        try {
            if (std::filesystem::exists(test_dir)) {
                std::filesystem::remove_all(test_dir);
            }
        } catch (std::exception const & e) {
            std::cerr << "Warning: Cleanup failed: " << e.what() << std::endl;
        }
    }

    [[nodiscard]] CSVEventSaveFormat defaultSaveFormat() const {
        CSVEventSaveFormat fmt;
        fmt.has_header = true;
        fmt.header = "Event";
        fmt.precision = 3;
        fmt.delimiter = ",";
        return fmt;
    }

    [[nodiscard]] CSVEventLoadFormat defaultLoadFormat() const {
        CSVEventLoadFormat fmt;
        fmt.delimiter = ",";
        fmt.has_header = true;
        fmt.event_column = 0;
        fmt.identifier_column = -1;
        fmt.base_name = "test_events";
        return fmt;
    }

    static void verifyEventEquality(DigitalEventSeries const & original,
                                    DigitalEventSeries const & loaded) {
        REQUIRE(loaded.size() == original.size());

        for (std::size_t i = 0; i < original.size(); ++i) {
            REQUIRE(loaded.getStoredEvent(i) == original.getStoredEvent(i));
        }
    }

protected:
    std::filesystem::path test_dir;
    std::string csv_filename;
    std::filesystem::path csv_filepath;
};

TEST_CASE_METHOD(DigitalEventCSVUnitTestFixture,
                 "DM - IO - DigitalEventSeries - CSV save and load round-trip",
                 "[DigitalEventSeries][CSV][IO][unit]") {

    SECTION("Single event round-trip") {
        std::vector<TimeFrameIndex> const times = {TimeFrameIndex(42)};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        bool const save_ok = save(csv_filepath.string(), original.get(), defaultSaveFormat());
        REQUIRE(save_ok);
        REQUIRE(std::filesystem::exists(csv_filepath));

        auto loaded_vec = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_vec.size() == 1);
        REQUIRE(loaded_vec[0] != nullptr);

        verifyEventEquality(*original, *loaded_vec[0]);
    }

    SECTION("Multiple events round-trip") {
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex(0), TimeFrameIndex(10), TimeFrameIndex(100),
                TimeFrameIndex(500), TimeFrameIndex(1000), TimeFrameIndex(9999)};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        bool const save_ok = save(csv_filepath.string(), original.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        auto loaded_vec = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_vec.size() == 1);
        verifyEventEquality(*original, *loaded_vec[0]);
    }

    SECTION("Empty event series") {
        std::vector<TimeFrameIndex> const times = {};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        bool const save_ok = save(csv_filepath.string(), original.get(), defaultSaveFormat());
        REQUIRE(save_ok);
        REQUIRE(std::filesystem::exists(csv_filepath));

        // The loader returns empty vector when no events found
        auto loaded_vec = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_vec.empty());
    }

    SECTION("Large event times round-trip") {
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex(50000), TimeFrameIndex(100000),
                TimeFrameIndex(500000), TimeFrameIndex(999999)};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        bool const save_ok = save(csv_filepath.string(), original.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        auto loaded_vec = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_vec.size() == 1);
        verifyEventEquality(*original, *loaded_vec[0]);
    }

    SECTION("Space-delimited round-trip") {
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex(5), TimeFrameIndex(15), TimeFrameIndex(25)};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        auto save_fmt = defaultSaveFormat();
        save_fmt.delimiter = " ";
        save_fmt.has_header = false;

        bool const save_ok = save(csv_filepath.string(), original.get(), save_fmt);
        REQUIRE(save_ok);

        auto load_fmt = defaultLoadFormat();
        load_fmt.delimiter = " ";
        load_fmt.has_header = false;

        auto loaded_vec = load(csv_filepath.string(), load_fmt);
        REQUIRE(loaded_vec.size() == 1);
        verifyEventEquality(*original, *loaded_vec[0]);
    }

    SECTION("CSV file contents are correct") {
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex(10), TimeFrameIndex(20)};
        auto const original = std::make_shared<DigitalEventSeries>(times);

        bool const save_ok = save(csv_filepath.string(), original.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        // Verify file contents
        std::ifstream file(csv_filepath);
        std::string line;

        REQUIRE(std::getline(file, line));
        REQUIRE(line == "Event");

        REQUIRE(std::getline(file, line));
        REQUIRE(line == "10");

        REQUIRE(std::getline(file, line));
        REQUIRE(line == "20");

        file.close();
    }

    SECTION("Path-free Format structs single-file and multi-file round-trip") {
        std::vector<TimeFrameIndex> const times_a = {
                TimeFrameIndex(3), TimeFrameIndex(17), TimeFrameIndex(204)};
        std::vector<TimeFrameIndex> const times_b = {
                TimeFrameIndex(12), TimeFrameIndex(88)};
        auto const series_a = std::make_shared<DigitalEventSeries>(times_a);
        auto const series_b = std::make_shared<DigitalEventSeries>(times_b);

        CSVEventSaveFormat save_fmt;
        save_fmt.delimiter = "\t";
        save_fmt.line_delim = "\r\n";
        save_fmt.has_header = true;
        save_fmt.header = "Event";
        save_fmt.precision = 3;

        auto const multi_dir = test_dir / "format_multi";
        std::filesystem::create_directories(multi_dir);
        auto const path_a = (multi_dir / "a_events.csv").string();
        auto const path_b = (multi_dir / "b_events.csv").string();

        REQUIRE(save(path_a, series_a.get(), save_fmt));
        REQUIRE(save(path_b, series_b.get(), save_fmt));

        CSVEventLoadFormat load_fmt;
        load_fmt.delimiter = "\t";
        load_fmt.has_header = true;
        load_fmt.event_column = 0;

        auto const single_loaded = load(path_a, load_fmt);
        REQUIRE(single_loaded.size() == 1);
        verifyEventEquality(*series_a, *single_loaded[0]);

        CSVEventMultiFileLoadFormat multi_fmt;
        multi_fmt.delimiter = "\t";
        multi_fmt.has_header = true;
        multi_fmt.event_column = 0;

        auto const multi_loaded = load(multi_dir.string(), multi_fmt);
        REQUIRE(multi_loaded.size() == 2);
        CHECK(multi_loaded[0].file_stem == "a_events");
        CHECK(multi_loaded[1].file_stem == "b_events");
        verifyEventEquality(*series_a, *multi_loaded[0].series);
        verifyEventEquality(*series_b, *multi_loaded[1].series);
    }
}

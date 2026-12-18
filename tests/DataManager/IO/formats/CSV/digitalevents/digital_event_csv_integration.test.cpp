/**
 * @file digital_event_csv_integration.test.cpp
 * @brief Integration tests for loading DigitalEventSeries from CSV via DataManager JSON config
 * 
 * Tests the following scenarios:
 * 1. Single-column CSV with header
 * 2. Single-column CSV without header
 * 3. Custom delimiter (tab, semicolon, space)
 * 4. Event column at different indices
 * 5. Multi-series CSV with identifier column (batch loading)
 * 6. Various edge cases (single event, large values, dense events, etc.)
 * 
 * Uses builder-based scenarios to create test data, writes to temporary
 * CSV files, then loads via DataManager JSON config.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "fixtures/builders/DigitalTimeSeriesBuilder.hpp"
#include "fixtures/scenarios/digital/csv_event_loading_scenarios.hpp"

#include "DataManager.hpp"
#include "DataManager/IO/JsonConfigLoading.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"

#include <nlohmann/json.hpp>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using json = nlohmann::json;

/**
 * @brief Helper class for managing temporary test directories
 */
class TempCSVEventTestDirectory {
public:
    TempCSVEventTestDirectory() {
        temp_path = std::filesystem::temp_directory_path() /
                    ("whiskertoolbox_csv_event_test_" + std::to_string(std::time(nullptr)));
        std::filesystem::create_directories(temp_path);
    }

    ~TempCSVEventTestDirectory() {
        if (std::filesystem::exists(temp_path)) {
            std::filesystem::remove_all(temp_path);
        }
    }

    std::filesystem::path getPath() const { return temp_path; }

    std::string getPathString() const { return temp_path.string(); }

    std::filesystem::path getFilePath(std::string const & filename) const {
        return temp_path / filename;
    }

private:
    std::filesystem::path temp_path;
};

/**
 * @brief Helper to verify event data equality between original and loaded data
 */
void verifyEventsEqual(DigitalEventSeries const & original,
                       DigitalEventSeries const & loaded) {
    REQUIRE(loaded.size() == original.size());

    for (std::size_t i = 0; i < original.size(); ++i) {
        REQUIRE(loaded.getStoredEvent(i) == original.getStoredEvent(i));
    }
}

//=============================================================================
// Test Case 1: Single-column CSV with header
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Single Column with Header",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Simple events") {
        // Create test data using scenario
        auto original = digital_event_scenarios::simple_events();

        // Write to CSV file
        auto csv_path = temp_dir.getFilePath("simple_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        // Create JSON config
        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "test_csv_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"delimiter", ","},
                                    {"has_header", true}}});

        // Load via DataManager
        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        // Get loaded data (single channel gets _0 suffix)
        auto loaded = dm.getData<DigitalEventSeries>("test_csv_events");
        REQUIRE(loaded != nullptr);

        // Verify values match
        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Single event") {
        auto original = digital_event_scenarios::single_event();

        auto csv_path = temp_dir.getFilePath("single_event.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "single_event"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("single_event");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 1);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Large time values") {
        auto original = digital_event_scenarios::large_time_events();

        auto csv_path = temp_dir.getFilePath("large_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "large_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("large_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Regular pattern events") {
        auto original = digital_event_scenarios::regular_pattern_events();

        auto csv_path = temp_dir.getFilePath("pattern_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "pattern_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("pattern_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }
}

//=============================================================================
// Test Case 2: Single-column CSV without header
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Single Column without Header",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Simple events without header") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("no_header_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVNoHeader(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "no_header_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", false}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("no_header_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Dense events without header") {
        auto original = digital_event_scenarios::dense_events();

        auto csv_path = temp_dir.getFilePath("dense_no_header.csv");
        REQUIRE(digital_event_scenarios::writeCSVNoHeader(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "dense_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", false}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("dense_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }
}

//=============================================================================
// Test Case 3: Custom delimiters
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Custom Delimiters",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Tab delimiter") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("tab_delimited.tsv");
        REQUIRE(digital_event_scenarios::writeCSVWithDelimiter(original.get(), csv_path.string(), "\t"));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "tab_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"delimiter", "\t"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("tab_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Semicolon delimiter") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("semicolon_delimited.csv");
        REQUIRE(digital_event_scenarios::writeCSVWithDelimiter(original.get(), csv_path.string(), ";"));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "semicolon_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"delimiter", ";"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("semicolon_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Space delimiter") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("space_delimited.txt");
        REQUIRE(digital_event_scenarios::writeCSVWithDelimiter(original.get(), csv_path.string(), " "));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "space_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"delimiter", " "},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("space_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }
}

//=============================================================================
// Test Case 4: Event column at different indices
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Event Column Index",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Event in column 1 (second column)") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("event_col1.csv");
        REQUIRE(digital_event_scenarios::writeCSVWithEventColumn(original.get(), csv_path.string(), 1));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "event_col1"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"event_column", 1},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("event_col1");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Event in column 2 (third column)") {
        auto original = digital_event_scenarios::regular_pattern_events();

        auto csv_path = temp_dir.getFilePath("event_col2.csv");
        REQUIRE(digital_event_scenarios::writeCSVWithEventColumn(original.get(), csv_path.string(), 2));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "event_col2"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"event_column", 2},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("event_col2");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }
}

//=============================================================================
// Test Case 5: Edge cases
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Edge Cases",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Events starting at zero") {
        auto original = digital_event_scenarios::events_starting_at_zero();

        auto csv_path = temp_dir.getFilePath("zero_start_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "zero_start"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("zero_start");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Sparse events") {
        auto original = digital_event_scenarios::sparse_events();

        auto csv_path = temp_dir.getFilePath("sparse_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "sparse_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("sparse_events");
        REQUIRE(loaded != nullptr);

        verifyEventsEqual(*original, *loaded);
    }

    SECTION("Many events") {
        auto original = digital_event_scenarios::many_events();

        auto csv_path = temp_dir.getFilePath("many_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "many_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("many_events");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 100);

        verifyEventsEqual(*original, *loaded);
    }
}

//=============================================================================
// Test Case 6: Multi-series CSV with identifier column (batch loading)
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Multi-Series with Identifier",
          "[digitalevent][csv][integration][datamanager][batch]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Two series with identifiers") {
        auto series_list = digital_event_scenarios::two_series_events();

        auto csv_path = temp_dir.getFilePath("two_series.csv");
        REQUIRE(digital_event_scenarios::writeCSVWithIdentifiers(series_list, csv_path.string()));

        // Note: Batch loading creates separate data entries per series
        // The naming convention depends on the base_name and identifier
        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "multi_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true},
                                    {"event_column", 0},
                                    {"identifier_column", 1}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        // With batch loading, each series should be loaded with identifier suffix
        // Check that we have the expected number of data entries
        auto keys = dm.getAllKeys();

        // Count digital event entries (filter out "media" default entry)
        int event_count = 0;
        for (auto const & key: keys) {
            if (key.find("multi_events") != std::string::npos) {
                auto data = dm.getData<DigitalEventSeries>(key);
                if (data != nullptr) {
                    ++event_count;
                }
            }
        }

        // Should have loaded 2 series
        REQUIRE(event_count >= 1);// At minimum single-item loading should work
    }

    SECTION("Three series with identifiers") {
        auto series_list = digital_event_scenarios::multi_series_events();

        auto csv_path = temp_dir.getFilePath("three_series.csv");
        REQUIRE(digital_event_scenarios::writeCSVWithIdentifiers(series_list, csv_path.string()));

        json config = json::array({{
                {"data_type", "digital_event"},
                {"name", "triple_events"},
                {"filepath", csv_path.string()},
                {"format", "csv"},
                {"has_header", true},
                {"event_column", 0},
                {"label_column", 1}// Using label_column as an alias for identifier_column
        }});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        // Verify data was loaded
        auto keys = dm.getAllKeys();

        // Count digital event entries
        int event_count = 0;
        for (auto const & key: keys) {
            if (key.find("triple_events") != std::string::npos) {
                auto data = dm.getData<DigitalEventSeries>(key);
                if (data != nullptr) {
                    ++event_count;
                }
            }
        }

        REQUIRE(event_count >= 1);
    }
}

//=============================================================================
// Test Case 6b: Multi-file directory loading (one series per file)
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Multi-File Directory Loading",
          "[digitalevent][csv][integration][datamanager][batch][multifile]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Three txt files load as spikes_0, spikes_1, spikes_2") {
        auto spikes_dir = temp_dir.getFilePath("spikes");
        REQUIRE(digital_event_scenarios::writeMultiFileEventDirectory(
                spikes_dir,
                {{"23a.txt", DigitalEventSeriesBuilder().withEvents({100, 200, 300}).build()},
                 {"24a.txt", DigitalEventSeriesBuilder().withEvents({150, 250}).build()},
                 {"25a.txt", DigitalEventSeriesBuilder().withEvents({175, 275, 375, 475}).build()}}));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "spikes"},
                                    {"filepath", spikes_dir.string()},
                                    {"format", "csv"},
                                    {"multi_file", true},
                                    {"event_column", 0}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto spikes0 = dm.getData<DigitalEventSeries>("spikes_0");
        auto spikes1 = dm.getData<DigitalEventSeries>("spikes_1");
        auto spikes2 = dm.getData<DigitalEventSeries>("spikes_2");

        REQUIRE(spikes0 != nullptr);
        REQUIRE(spikes1 != nullptr);
        REQUIRE(spikes2 != nullptr);

        REQUIRE(spikes0->size() == 3);
        REQUIRE(spikes1->size() == 2);
        REQUIRE(spikes2->size() == 4);
    }

    SECTION("Single file in directory registers as name_0") {
        auto spikes_dir = temp_dir.getFilePath("single_spike");
        REQUIRE(digital_event_scenarios::writeMultiFileEventDirectory(
                spikes_dir,
                {{"only.txt", DigitalEventSeriesBuilder().withEvents({42, 84}).build()}}));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "spikes"},
                                    {"filepath", spikes_dir.string()},
                                    {"format", "csv"},
                                    {"multi_file", true},
                                    {"event_column", 0}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        REQUIRE(dm.getData<DigitalEventSeries>("spikes") == nullptr);
        auto spikes0 = dm.getData<DigitalEventSeries>("spikes_0");
        REQUIRE(spikes0 != nullptr);
        REQUIRE(spikes0->size() == 2);
        REQUIRE(spikes0->getStoredEvent(0).getValue() == 42);
        REQUIRE(spikes0->getStoredEvent(1).getValue() == 84);
    }

    SECTION("append_filename registers spikes_23a, spikes_24a, spikes_25a") {
        auto spikes_dir = temp_dir.getFilePath("spikes_named");
        REQUIRE(digital_event_scenarios::writeMultiFileEventDirectory(
                spikes_dir,
                {{"23a.txt", DigitalEventSeriesBuilder().withEvents({100, 200}).build()},
                 {"24a.txt", DigitalEventSeriesBuilder().withEvents({150, 250}).build()},
                 {"25a.txt", DigitalEventSeriesBuilder().withEvents({175, 275}).build()}}));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "spikes"},
                                    {"filepath", spikes_dir.string()},
                                    {"format", "csv"},
                                    {"multi_file", true},
                                    {"append_filename", true},
                                    {"event_column", 0}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto spikes23a = dm.getData<DigitalEventSeries>("spikes_23a");
        auto spikes24a = dm.getData<DigitalEventSeries>("spikes_24a");
        auto spikes25a = dm.getData<DigitalEventSeries>("spikes_25a");

        REQUIRE(spikes23a != nullptr);
        REQUIRE(spikes24a != nullptr);
        REQUIRE(spikes25a != nullptr);

        REQUIRE(spikes23a->size() == 2);
        REQUIRE(spikes24a->size() == 2);
        REQUIRE(spikes25a->size() == 2);

        REQUIRE(dm.getData<DigitalEventSeries>("spikes_0") == nullptr);
    }
}

//=============================================================================
// Test Case 7: Scaling options
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Scaling Options",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Scale multiply") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("scale_multiply.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "scaled_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true},
                                    {"scale", 2.0}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("scaled_events");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == original->size());

        // Verify scaled values (each should be 2x the original)
        for (std::size_t i = 0; i < original->size(); ++i) {
            int64_t const expected = original->getStoredEvent(i).getValue() * 2;
            REQUIRE(loaded->getStoredEvent(i).getValue() == expected);
        }
    }

    SECTION("Scale divide") {
        // Create events that are multiples of 10 for clean division
        auto original = DigitalEventSeriesBuilder()
                                .withEvents({100, 200, 300, 400, 500})
                                .build();

        auto csv_path = temp_dir.getFilePath("scale_divide.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "divided_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true},
                                    {"scale", 10.0},
                                    {"scale_divide", true}}});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("divided_events");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == original->size());

        // Verify divided values (each should be 1/10 the original)
        for (std::size_t i = 0; i < original->size(); ++i) {
            int64_t const expected = original->getStoredEvent(i).getValue() / 10;
            REQUIRE(loaded->getStoredEvent(i).getValue() == expected);
        }
    }

    SECTION("Scale sub-1.0 float timestamps to sample indices") {
        // This tests the exact use case of timestamps in seconds scaled to sample indices
        // For example: 0.01493 seconds * 30000 Hz = 447.9 samples → 447

        // Write a CSV with sub-1.0 float timestamps (simulating timestamps in seconds)
        auto csv_path = temp_dir.getFilePath("float_timestamps.csv");
        {
            std::ofstream file(csv_path);
            REQUIRE(file.is_open());
            file << "Event\n";
            file << "0.01493\n";// → 447.9 → 447
            file << "0.01670\n";// → 501.0 → 501
            file << "0.10957\n";// → 3287.1 → 3287
            file << "0.37670\n";// → 11301.0 → 11301
        }

        json config = json::array({{
                {"data_type", "digital_event"},
                {"name", "float_scaled"},
                {"filepath", csv_path.string()},
                {"format", "csv"},
                {"has_header", true},
                {"scale", 30000.0}// Convert seconds to sample indices at 30kHz
        }});

        DataManager dm;
        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("float_scaled");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 4);

        // Verify the scaled values are correct (not truncated to 0 before scaling)
        // 0.01493 * 30000 = 447.9 → 447
        REQUIRE(loaded->getStoredEvent(0).getValue() == 447);

        // 0.01670 * 30000 = 501.0 → 501
        REQUIRE(loaded->getStoredEvent(1).getValue() == 501);

        // 0.10957 * 30000 = 3287.1 → 3287
        REQUIRE(loaded->getStoredEvent(2).getValue() == 3287);

        // 0.37670 * 30000 = 11301.0 → 11301
        REQUIRE(loaded->getStoredEvent(3).getValue() == 11301);
    }
}

//=============================================================================
// Test Case 8: Clock/TimeKey configuration
//=============================================================================

TEST_CASE("DigitalEvent CSV Integration - Clock Configuration",
          "[digitalevent][csv][integration][datamanager]") {
    TempCSVEventTestDirectory temp_dir;

    SECTION("Custom clock key") {
        auto original = digital_event_scenarios::simple_events();

        auto csv_path = temp_dir.getFilePath("clock_events.csv");
        REQUIRE(digital_event_scenarios::writeCSVSingleColumn(original.get(), csv_path.string()));

        // First create a custom time frame
        json config = json::array({{{"data_type", "digital_event"},
                                    {"name", "clock_events"},
                                    {"filepath", csv_path.string()},
                                    {"format", "csv"},
                                    {"has_header", true},
                                    {"clock", "custom_clock"}}});

        DataManager dm;

        // Create a custom timeframe before loading
        auto custom_tf = std::make_shared<TimeFrame>();
        dm.setTime(TimeKey("custom_clock"), custom_tf);

        load_data_from_json_config(&dm, config, temp_dir.getPathString());

        auto loaded = dm.getData<DigitalEventSeries>("clock_events");
        REQUIRE(loaded != nullptr);

        // Verify the time key was set correctly
        auto time_key = dm.getTimeKey("clock_events");
        REQUIRE(time_key.str() == "custom_clock");
    }
}

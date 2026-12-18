/**
 * @file digital_event_binary_integration.test.cpp
 * @brief Unit and integration tests for binary DigitalEventSeries loading
 */

#include <catch2/catch_test_macros.hpp>

#include "DataManager.hpp"
#include "DataManager/IO/JsonConfigLoading.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "IO/formats/Binary/BinaryFormatLoader.hpp"
#include "IO/formats/Binary/digitaltimeseries/Digital_Event_Series_Binary.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

class TempBinaryEventTestDir {
public:
    TempBinaryEventTestDir() {
        _path = std::filesystem::temp_directory_path() / "whiskertoolbox_binary_event_test";
        std::filesystem::create_directories(_path);
    }

    ~TempBinaryEventTestDir() {
        std::error_code ec;
        std::filesystem::remove_all(_path, ec);
    }

    [[nodiscard]] std::filesystem::path file(std::string const & name) const {
        return _path / name;
    }

    [[nodiscard]] std::string pathString() const { return _path.string(); }

private:
    std::filesystem::path _path;
};

template<typename T>
void writeBinaryWords(std::filesystem::path const & path,
                      std::vector<T> const & words,
                      std::size_t header_bytes = 0) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    if (header_bytes > 0) {
        std::vector<char> header(header_bytes, 0);
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
    }
    out.write(reinterpret_cast<char const *>(words.data()),
              static_cast<std::streamsize>(words.size() * sizeof(T)));
    REQUIRE(out.good());
}

}// namespace

TEST_CASE("BinaryDigitalLoadFormat - rising and falling edge detection",
          "[digitalevent][binary][unit]") {
    TempBinaryEventTestDir const dir;
    auto const bin_path = dir.file("events_u16.bin");

    // Channel 3 (bit 3 = 0x0008):
    // Low: 0..2, High: 3..5 (rising at 3), Low: 6..7 (falling at 6), High: 8..9 (rising at 8)
    std::vector<uint16_t> words(10, 0);
    words[3] = 1U << 3;
    words[4] = 1U << 3;
    words[5] = 1U << 3;
    words[8] = 1U << 3;
    words[9] = 1U << 3;
    writeBinaryWords(bin_path, words, 16);

    SECTION("Rising edges") {
        BinaryDigitalLoadFormat fmt;
        fmt.header_size_bytes = 16;
        fmt.data_type_bytes = 2;
        fmt.channel = 3;
        fmt.transition_type = BinaryTransitionType::rising;

        auto const events = loadBinaryEvents(bin_path.string(), fmt);
        REQUIRE(events.size() == 2);
        CHECK(events[0] == TimeFrameIndex(3));
        CHECK(events[1] == TimeFrameIndex(8));
    }

    SECTION("Falling edges") {
        BinaryDigitalLoadFormat fmt;
        fmt.header_size_bytes = 16;
        fmt.data_type_bytes = 2;
        fmt.channel = 3;
        fmt.transition_type = BinaryTransitionType::falling;

        auto const events = loadBinaryEvents(bin_path.string(), fmt);
        REQUIRE(events.size() == 1);
        CHECK(events[0] == TimeFrameIndex(6));
    }
}

TEST_CASE("BinaryDigitalLoadFormat - 64-bit word high channel extraction",
          "[digitalevent][binary][unit]") {
    TempBinaryEventTestDir const dir;
    auto const bin_path = dir.file("events_u64.bin");

    // Bit 40 tests that shifting works for channels >= 32
    std::vector<uint64_t> words(8, 0);
    words[2] = uint64_t{1} << 40;
    words[3] = uint64_t{1} << 40;
    words[6] = uint64_t{1} << 40;
    writeBinaryWords(bin_path, words);

    BinaryDigitalLoadFormat fmt;
    fmt.data_type_bytes = 8;
    fmt.channel = 40;
    fmt.transition_type = BinaryTransitionType::rising;

    auto series = loadIntoDigitalEventSeries(bin_path.string(), fmt);
    REQUIRE(series != nullptr);
    REQUIRE(series->size() == 2);

    CHECK(series->getStoredEvent(0) == TimeFrameIndex(2));
    CHECK(series->getStoredEvent(1) == TimeFrameIndex(6));
}

TEST_CASE("DigitalEvent Binary Integration - DataManager JSON config",
          "[digitalevent][binary][integration][datamanager]") {
    TempBinaryEventTestDir const dir;
    auto const bin_path = dir.file("dm_events.bin");

    std::vector<uint8_t> const words = {0, 0, 1, 1, 0, 1, 0, 0};
    writeBinaryWords(bin_path, words, 8);

    SECTION("Full explicit BinaryDigitalLoadFormat JSON config") {
        nlohmann::json const config = nlohmann::json::array({{
                {"data_type", "digital_event"},
                {"name", "ttl_events"},
                {"filepath", bin_path.string()},
                {"format", "binary"},
                {"header_size_bytes", 8},
                {"data_type_bytes", 1},
                {"channel", 0},
                {"transition_type", "rising"},
        }});

        DataManager dm;
        load_data_from_json_config(&dm, config, dir.pathString());

        auto loaded = dm.getData<DigitalEventSeries>("ttl_events");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 2);
        CHECK(loaded->getStoredEvent(0) == TimeFrameIndex(2));
        CHECK(loaded->getStoredEvent(1) == TimeFrameIndex(5));
    }

    SECTION("Defaults via DefaultIfMissing for uint16 channel 0 rising") {
        auto const default_path = dir.file("dm_events_defaults.bin");
        std::vector<uint16_t> const u16_words = {0, 1, 1, 0, 1};
        writeBinaryWords(default_path, u16_words);

        nlohmann::json const config = nlohmann::json::array({{
                {"data_type", "digital_event"},
                {"name", "default_events"},
                {"filepath", default_path.string()},
                {"format", "binary"},
        }});

        DataManager dm;
        load_data_from_json_config(&dm, config, dir.pathString());

        auto loaded = dm.getData<DigitalEventSeries>("default_events");
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 2);
        CHECK(loaded->getStoredEvent(0) == TimeFrameIndex(1));
        CHECK(loaded->getStoredEvent(1) == TimeFrameIndex(4));
    }

    SECTION("Missing file returns error") {
        BinaryFormatLoader const loader;
        auto const result = loader.load(
                dir.file("does_not_exist.bin").string(),
                DM_DataType::DigitalEvent,
                nlohmann::json{{"channel", 0}, {"transition_type", "rising"}});
        CHECK_FALSE(result.success);
    }

    SECTION("Invalid transition_type returns error") {
        BinaryFormatLoader const loader;
        auto const result = loader.load(
                bin_path.string(),
                DM_DataType::DigitalEvent,
                nlohmann::json{{"data_type_bytes", 1}, {"transition_type", "both"}});
        CHECK_FALSE(result.success);
    }
}

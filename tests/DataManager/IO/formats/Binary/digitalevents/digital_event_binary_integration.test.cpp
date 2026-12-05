/**
 * @file digital_event_binary_integration.test.cpp
 * @brief Unit and integration tests for binary DigitalEventSeries loading
 */

#include <catch2/catch_test_macros.hpp>

#include "DataManager.hpp"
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

TEST_CASE("BinaryEventLoaderOptions - rising and falling edge detection",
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
        BinaryEventLoaderOptions opts;
        opts.filepath = bin_path.string();
        opts.header_size_bytes = 16;
        opts.data_type_bytes = 2;
        opts.channel = 3;
        opts.transition_type = "rising";

        auto const events = load(opts);
        REQUIRE(events.size() == 2);
        CHECK(events[0] == TimeFrameIndex(3));
        CHECK(events[1] == TimeFrameIndex(8));
    }

    SECTION("Falling edges") {
        BinaryEventLoaderOptions opts;
        opts.filepath = bin_path.string();
        opts.header_size_bytes = 16;
        opts.data_type_bytes = 2;
        opts.channel = 3;
        opts.transition_type = "falling";

        auto const events = load(opts);
        REQUIRE(events.size() == 1);
        CHECK(events[0] == TimeFrameIndex(6));
    }
}

TEST_CASE("BinaryEventLoaderOptions - 64-bit word high channel extraction",
          "[digitalevent][binary][unit]") {
    TempBinaryEventTestDir const dir;
    auto const bin_path = dir.file("events_u64.bin");

    // Bit 40 tests that shifting works for channels >= 32
    std::vector<uint64_t> words(8, 0);
    words[2] = uint64_t{1} << 40;
    words[3] = uint64_t{1} << 40;
    words[6] = uint64_t{1} << 40;
    writeBinaryWords(bin_path, words);

    BinaryEventLoaderOptions opts;
    opts.filepath = bin_path.string();
    opts.data_type_bytes = 8;
    opts.channel = 40;
    opts.transition_type = "rising";

    auto series = loadIntoDigitalEventSeries(opts);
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

    SECTION("Full explicit BinaryEventLoaderOptions JSON config") {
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

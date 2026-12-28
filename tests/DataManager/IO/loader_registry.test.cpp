/**
 * @file loader_registry.test.cpp
 * @brief Tests for LoaderInfo and getSupportedLoadFormats() registry queries.
 */
#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderInfo.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Binary/BinaryFormatLoader.hpp"
#include "IO/formats/CSV/CSVLoader.hpp"
#include "IO/formats/CSV/lines/Line_Data_CSV_Schema.hpp"
#include "IO/formats/Numpy/NumpyFormatLoader.hpp"
#include "IO/formats/Numpy/tensordata/Tensor_Data_numpy_Schema.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#ifdef ENABLE_CAPNPROTO
#include "IO/formats/CapnProto/CapnProtoFormatLoader.hpp"
#endif

#ifdef ENABLE_HDF5
#include "IO/formats/HDF5/HDF5FormatLoader.hpp"
#endif

#ifdef ENABLE_OPENCV
#include "IO/formats/OpenCV/OpenCVFormatLoader.hpp"
#endif

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// ============================================================================
// Fresh registry tests (no loaders registered)
// ============================================================================

TEST_CASE("getSupportedLoadFormats returns empty for fresh registry", "[LoaderRegistry]") {
    LoaderRegistry const registry;
    auto all = registry.getSupportedLoadFormats();
    REQUIRE(all.empty());
}

TEST_CASE("getSupportedLoadFormats with dataType returns empty for fresh registry", "[LoaderRegistry]") {
    LoaderRegistry const registry;
    auto points = registry.getSupportedLoadFormats(DM_DataType::Points);
    REQUIRE(points.empty());

    auto analog = registry.getSupportedLoadFormats(DM_DataType::Analog);
    REQUIRE(analog.empty());
}

// ============================================================================
// Registry with loaders that have no LoaderInfo → queries return empty
// ============================================================================

namespace {

/// Minimal stub loader that does NOT override getLoaderInfo() (uses default empty).
class StubLoaderNoInfo : public IFormatLoader {
public:
    [[nodiscard]] LoadResult load(std::string const & /*filepath*/,
                                  DM_DataType /*dataType*/,
                                  nlohmann::json const & /*config*/) const override {
        return LoadResult("stub-no-info");
    }

    [[nodiscard]] bool supportsFormat(std::string const & format,
                                      DM_DataType dataType) const override {
        return format == "noinfo" && dataType == DM_DataType::Line;
    }

    [[nodiscard]] std::string getLoaderName() const override { return "StubLoaderNoInfo"; }
};

}// anonymous namespace

TEST_CASE("getSupportedLoadFormats returns empty when loaders have no info", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderNoInfo>());

    auto all = registry.getSupportedLoadFormats();
    REQUIRE(all.empty());
}

TEST_CASE("getSupportedLoadFormats filtered by type returns empty when no info registered", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderNoInfo>());

    auto line_loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
    REQUIRE(line_loaders.empty());
}

// ============================================================================
// Custom loader with LoaderInfo (verifies plumbing)
// ============================================================================

namespace {

/// Minimal stub loader that reports one loader via getLoaderInfo().
class StubLoaderWithInfo : public IFormatLoader {
public:
    [[nodiscard]] LoadResult load(std::string const & /*filepath*/,
                                  DM_DataType /*dataType*/,
                                  nlohmann::json const & /*config*/) const override {
        return LoadResult("stub");
    }

    [[nodiscard]] bool supportsFormat(std::string const & format,
                                      DM_DataType dataType) const override {
        return format == "stub" && dataType == DM_DataType::Points;
    }

    [[nodiscard]] std::string getLoaderName() const override { return "StubLoaderWithInfo"; }

    [[nodiscard]] std::vector<LoaderInfo> getLoaderInfo() const override {
        LoaderInfo info;
        info.format = "stub";
        info.data_type = DM_DataType::Points;
        info.description = "Stub point loader for testing";
        info.supports_batch = false;
        // schema left default-constructed (empty)
        return {info};
    }
};

/// Stub loader with batch support flag set.
class StubBatchLoader : public IFormatLoader {
public:
    [[nodiscard]] LoadResult load(std::string const & /*filepath*/,
                                  DM_DataType /*dataType*/,
                                  nlohmann::json const & /*config*/) const override {
        return LoadResult("stub-batch");
    }

    [[nodiscard]] bool supportsFormat(std::string const & format,
                                      DM_DataType dataType) const override {
        return format == "stub_batch" && dataType == DM_DataType::Analog;
    }

    [[nodiscard]] std::string getLoaderName() const override { return "StubBatchLoader"; }

    [[nodiscard]] std::vector<LoaderInfo> getLoaderInfo() const override {
        LoaderInfo info;
        info.format = "stub_batch";
        info.data_type = DM_DataType::Analog;
        info.description = "Stub batch analog loader for testing";
        info.supports_batch = true;
        return {info};
    }
};

}// anonymous namespace

TEST_CASE("getSupportedLoadFormats returns entries from registered loaders", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderWithInfo>());

    auto all = registry.getSupportedLoadFormats();
    REQUIRE(all.size() == 1);
    REQUIRE(all[0].format == "stub");
    REQUIRE(all[0].data_type == DM_DataType::Points);
    REQUIRE(all[0].description == "Stub point loader for testing");
    REQUIRE_FALSE(all[0].supports_batch);
}

TEST_CASE("getSupportedLoadFormats filters by data type correctly", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderWithInfo>());

    auto points = registry.getSupportedLoadFormats(DM_DataType::Points);
    REQUIRE(points.size() == 1);
    REQUIRE(points[0].format == "stub");

    auto lines = registry.getSupportedLoadFormats(DM_DataType::Line);
    REQUIRE(lines.empty());

    auto analog = registry.getSupportedLoadFormats(DM_DataType::Analog);
    REQUIRE(analog.empty());
}

TEST_CASE("getSupportedLoadFormats aggregates from multiple loaders", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderWithInfo>());
    registry.registerLoader(std::make_unique<StubBatchLoader>());

    auto all = registry.getSupportedLoadFormats();
    REQUIRE(all.size() == 2);

    auto points = registry.getSupportedLoadFormats(DM_DataType::Points);
    REQUIRE(points.size() == 1);

    auto analog = registry.getSupportedLoadFormats(DM_DataType::Analog);
    REQUIRE(analog.size() == 1);
    REQUIRE(analog[0].supports_batch);
}

TEST_CASE("LoaderInfo supports_batch flag is preserved through registry", "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubBatchLoader>());

    auto all = registry.getSupportedLoadFormats();
    REQUIRE(all.size() == 1);
    REQUIRE(all[0].supports_batch);
}

// ============================================================================
// BinaryFormatLoader::getLoaderInfo() schema verification
// ============================================================================

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryDigitalLoadFormat interval schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto interval_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalInterval);
    REQUIRE(interval_loaders.size() == 1);

    auto const & info = interval_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::DigitalInterval);
    CHECK_FALSE(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 4);
    CHECK(info.schema.field("filepath") == nullptr);

    auto const * header_size = info.schema.field("header_size_bytes");
    REQUIRE(header_size != nullptr);
    CHECK_FALSE(header_size->tooltip.empty());
    CHECK(header_size->min_value == std::optional<double>{0.0});

    auto const * data_type_bytes = info.schema.field("data_type_bytes");
    REQUIRE(data_type_bytes != nullptr);
    CHECK_FALSE(data_type_bytes->tooltip.empty());
    CHECK(data_type_bytes->min_value == std::optional<double>{1.0});
    CHECK(data_type_bytes->max_value == std::optional<double>{8.0});

    auto const * channel = info.schema.field("channel");
    REQUIRE(channel != nullptr);
    CHECK_FALSE(channel->tooltip.empty());
    CHECK(channel->min_value == std::optional<double>{0.0});

    auto const * transition_type = info.schema.field("transition_type");
    REQUIRE(transition_type != nullptr);
    CHECK_FALSE(transition_type->tooltip.empty());
    CHECK(transition_type->type_name == "enum");
    CHECK(transition_type->allowed_values == std::vector<std::string>{"rising", "falling"});

    SECTION("BinaryDigitalLoadFormat loads and validates intervals via LoaderRegistry") {
        auto const tmp_dir =
                std::filesystem::temp_directory_path() / "whisker_binary_interval_fmt_test";
        std::filesystem::remove_all(tmp_dir);
        std::filesystem::create_directories(tmp_dir);

        auto const bin_path = (tmp_dir / "intervals.bin").string();
        {
            std::ofstream f(bin_path, std::ios::binary);
            std::vector<uint16_t> const words = {0, 0, 4, 4, 4, 0, 0, 4, 0};
            f.write(reinterpret_cast<char const *>(words.data()),
                    static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
        }

        auto const result = registry.tryLoad(
                "binary", DM_DataType::DigitalInterval, bin_path,
                nlohmann::json{{"data_type_bytes", 2}, {"channel", 2}, {"transition_type", "rising"}});
        REQUIRE(result.success);
        auto series = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
        REQUIRE(series != nullptr);
        REQUIRE(series->size() == 2);
        CHECK(series->getStoredInterval(0).start == TimeFrameIndex(2));
        CHECK(series->getStoredInterval(0).end == TimeFrameIndex(4));
        CHECK(series->getStoredInterval(1).start == TimeFrameIndex(7));
        CHECK(series->getStoredInterval(1).end == TimeFrameIndex(7));

        // Validation rejects invalid enum, invalid word width, negative/out-of-range channel
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalInterval, bin_path,
                                     nlohmann::json{{"transition_type", "both"}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalInterval, bin_path,
                                     nlohmann::json{{"data_type_bytes", 3}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalInterval, bin_path,
                                     nlohmann::json{{"channel", -1}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalInterval, bin_path,
                                     nlohmann::json{{"data_type_bytes", 1}, {"channel", 8}})
                            .success);

        std::filesystem::remove_all(tmp_dir);
    }
}

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryAnalogLoadFormat schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto analog_loaders = registry.getSupportedLoadFormats(DM_DataType::Analog);
    REQUIRE(analog_loaders.size() == 1);

    auto const & info = analog_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::Analog);
    CHECK(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 10);
    CHECK(info.schema.field("filepath") == nullptr);
    CHECK(info.schema.field("parent_dir") == nullptr);

    for (auto const & field: info.schema.fields) {
        INFO("Checking tooltip for field: " << field.name);
        CHECK_FALSE(field.tooltip.empty());
    }

    auto const * binary_data_type = info.schema.field("binary_data_type");
    REQUIRE(binary_data_type != nullptr);
    CHECK(binary_data_type->type_name == "enum");
    CHECK(binary_data_type->allowed_values ==
          std::vector<std::string>{"int8", "int16", "uint16", "float32", "float64"});

    auto const * num_channels = info.schema.field("num_channels");
    REQUIRE(num_channels != nullptr);
    CHECK(num_channels->min_value == std::optional<double>{1.0});

    auto const * stride = info.schema.field("stride");
    REQUIRE(stride != nullptr);
    CHECK(stride->min_value == std::optional<double>{1.0});

    auto const * offset = info.schema.field("offset");
    REQUIRE(offset != nullptr);
    CHECK(offset->min_value == std::optional<double>{0.0});

    SECTION("BinaryAnalogLoadFormat loads and validates via LoaderRegistry") {
        auto const tmp_dir =
                std::filesystem::temp_directory_path() / "whisker_binary_analog_fmt_test";
        std::filesystem::remove_all(tmp_dir);
        std::filesystem::create_directories(tmp_dir);

        auto const bin_path = (tmp_dir / "samples.bin").string();
        {
            std::ofstream f(bin_path, std::ios::binary);
            std::vector<int16_t> const raw = {10, 100, 20, 200, 30, 300};
            f.write(reinterpret_cast<char const *>(raw.data()),
                    static_cast<std::streamsize>(raw.size() * sizeof(int16_t)));
        }

        auto const batch = registry.tryLoadBatch(
                "binary", DM_DataType::Analog, bin_path,
                nlohmann::json{{"num_channels", 2}, {"binary_data_type", "int16"}});
        REQUIRE(batch.success);
        REQUIRE(batch.results.size() == 2);
        auto ch0 = std::get<std::shared_ptr<AnalogTimeSeries>>(batch.results[0].data);
        auto ch1 = std::get<std::shared_ptr<AnalogTimeSeries>>(batch.results[1].data);
        REQUIRE(ch0 != nullptr);
        REQUIRE(ch1 != nullptr);
        CHECK(ch0->getNumSamples() == 3);
        CHECK(ch1->getNumSamples() == 3);

        // Validation catches invalid enum string, num_channels < 1, header_size < 0, stride < 1
        CHECK_FALSE(registry.tryLoadBatch("binary", DM_DataType::Analog, bin_path,
                                          nlohmann::json{{"binary_data_type", "int128"}})
                            .success);
        CHECK_FALSE(registry.tryLoadBatch("binary", DM_DataType::Analog, bin_path,
                                          nlohmann::json{{"num_channels", 0}})
                            .success);
        CHECK_FALSE(registry.tryLoadBatch("binary", DM_DataType::Analog, bin_path,
                                          nlohmann::json{{"header_size", -4}})
                            .success);
        CHECK_FALSE(registry.tryLoadBatch("binary", DM_DataType::Analog, bin_path,
                                          nlohmann::json{{"stride", 0}})
                            .success);

        std::filesystem::remove_all(tmp_dir);
    }
}

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryDigitalLoadFormat event schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto event_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalEvent);
    REQUIRE(event_loaders.size() == 1);

    auto const & info = event_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::DigitalEvent);
    CHECK_FALSE(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 4);
    CHECK(info.schema.field("filepath") == nullptr);
    for (auto const & field: info.schema.fields) {
        INFO("Checking tooltip for field: " << field.name);
        CHECK_FALSE(field.tooltip.empty());
    }

    auto const * transition_type = info.schema.field("transition_type");
    REQUIRE(transition_type != nullptr);
    CHECK(transition_type->type_name == "enum");
    CHECK(transition_type->allowed_values == std::vector<std::string>{"rising", "falling"});

    auto const * data_type_bytes = info.schema.field("data_type_bytes");
    REQUIRE(data_type_bytes != nullptr);
    CHECK(data_type_bytes->min_value == std::optional<double>{1.0});
    CHECK(data_type_bytes->max_value == std::optional<double>{8.0});

    SECTION("BinaryDigitalLoadFormat loads and validates events via LoaderRegistry") {
        auto const tmp_dir =
                std::filesystem::temp_directory_path() / "whisker_binary_event_fmt_test";
        std::filesystem::remove_all(tmp_dir);
        std::filesystem::create_directories(tmp_dir);

        auto const bin_path = (tmp_dir / "events.bin").string();
        {
            std::ofstream f(bin_path, std::ios::binary);
            std::vector<uint8_t> const words = {0, 8, 8, 0, 8};
            f.write(reinterpret_cast<char const *>(words.data()),
                    static_cast<std::streamsize>(words.size()));
        }

        auto const result = registry.tryLoad(
                "binary", DM_DataType::DigitalEvent, bin_path,
                nlohmann::json{{"data_type_bytes", 1}, {"channel", 3}, {"transition_type", "rising"}});
        REQUIRE(result.success);
        auto series = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
        REQUIRE(series != nullptr);
        REQUIRE(series->size() == 2);
        CHECK(series->getStoredEvent(0) == TimeFrameIndex(1));
        CHECK(series->getStoredEvent(1) == TimeFrameIndex(4));

        // Validation rejects invalid enum, word width, and out-of-range channel
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalEvent, bin_path,
                                     nlohmann::json{{"transition_type", "edge"}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalEvent, bin_path,
                                     nlohmann::json{{"data_type_bytes", 6}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::DigitalEvent, bin_path,
                                     nlohmann::json{{"data_type_bytes", 1}, {"channel", 8}})
                            .success);

        std::filesystem::remove_all(tmp_dir);
    }
}

// ============================================================================
// CSVLoader::getLoaderInfo() / getSaverInfo() schema verification
// ============================================================================

TEST_CASE("CSVLoader Analog loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVAnalogLoadFormat via getLoaderInfo") {
        auto analog_loaders = registry.getSupportedLoadFormats(DM_DataType::Analog);
        REQUIRE(analog_loaders.size() == 1);

        auto const & info = analog_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Analog);
        CHECK_FALSE(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
            CHECK_FALSE(field.is_optional);
        }

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});

        auto const * time_col = info.schema.field("time_column");
        REQUIRE(time_col != nullptr);
        CHECK(time_col->min_value == std::optional<double>{0.0});

        auto const * data_col = info.schema.field("data_column");
        REQUIRE(data_col != nullptr);
        CHECK(data_col->min_value == std::optional<double>{0.0});
    }

    SECTION("CSVAnalogSaveFormat via getSaverInfo") {
        auto analog_savers = registry.getSupportedSaveFormats(DM_DataType::Analog);
        REQUIRE(analog_savers.size() == 1);

        auto const & info = analog_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Analog);
        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * precision = info.schema.field("precision");
        REQUIRE(precision != nullptr);
        CHECK(precision->min_value == std::optional<double>{0.0});
        CHECK(precision->max_value == std::optional<double>{15.0});
    }
}

TEST_CASE("CSVLoader DigitalEvent loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVEventLoadFormat and CSVEventMultiFileLoadFormat via getLoaderInfo") {
        auto event_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalEvent);
        REQUIRE(event_loaders.size() == 2);

        auto const & single_info = event_loaders[0];
        CHECK(single_info.format == "csv");
        CHECK(single_info.data_type == DM_DataType::DigitalEvent);
        CHECK(single_info.supports_batch);
        CHECK_FALSE(single_info.is_directory);

        REQUIRE(single_info.schema.fields.size() == 7);
        CHECK(single_info.schema.field("filepath") == nullptr);
        for (auto const & field: single_info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * delimiter = single_info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});

        auto const * event_col = single_info.schema.field("event_column");
        REQUIRE(event_col != nullptr);
        CHECK(event_col->min_value == std::optional<double>{0.0});

        auto const & multi_info = event_loaders[1];
        CHECK(multi_info.format == "csv_multi");
        CHECK(multi_info.data_type == DM_DataType::DigitalEvent);
        CHECK(multi_info.supports_batch);
        CHECK(multi_info.is_directory);

        REQUIRE(multi_info.schema.fields.size() == 8);
        CHECK(multi_info.schema.field("parent_dir") == nullptr);
        CHECK(multi_info.schema.field("append_filename") != nullptr);
        for (auto const & field: multi_info.schema.fields) {
            INFO("Checking tooltip for multi-file field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
        auto const * multi_event_col = multi_info.schema.field("event_column");
        REQUIRE(multi_event_col != nullptr);
        CHECK(multi_event_col->min_value == std::optional<double>{0.0});
    }

    SECTION("CSVEventSaveFormat via getSaverInfo") {
        auto event_savers = registry.getSupportedSaveFormats(DM_DataType::DigitalEvent);
        REQUIRE(event_savers.size() == 1);

        auto const & info = event_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalEvent);
        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * precision = info.schema.field("precision");
        REQUIRE(precision != nullptr);
        CHECK(precision->min_value == std::optional<double>{0.0});
        CHECK(precision->max_value == std::optional<double>{15.0});
    }
}

TEST_CASE("CSVLoader DigitalInterval loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVIntervalLoadFormat and MultiColumnBinaryCSV via getLoaderInfo") {
        auto interval_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalInterval);
        REQUIRE(interval_loaders.size() == 2);

        auto const & info = interval_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalInterval);
        CHECK(info.supports_batch);
        CHECK_FALSE(info.is_directory);

        REQUIRE(info.schema.fields.size() == 4);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});

        auto const * start_col = info.schema.field("start_column");
        REQUIRE(start_col != nullptr);
        CHECK(start_col->min_value == std::optional<double>{0.0});

        auto const * end_col = info.schema.field("end_column");
        REQUIRE(end_col != nullptr);
        CHECK(end_col->min_value == std::optional<double>{0.0});

        auto const & bin_info = interval_loaders[1];
        CHECK(bin_info.format == "csv_binary_state");
        CHECK(bin_info.data_type == DM_DataType::DigitalInterval);
        CHECK(bin_info.supports_batch);
        REQUIRE(bin_info.schema.fields.size() == 7);
        CHECK(bin_info.schema.field("filepath") == nullptr);
        CHECK(bin_info.schema.field("all_columns") != nullptr);
        for (auto const & field: bin_info.schema.fields) {
            INFO("Checking tooltip for binary_state field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto time_loaders = registry.getSupportedLoadFormats(DM_DataType::Time);
        REQUIRE(time_loaders.size() == 1);
        CHECK(time_loaders[0].format == "csv_binary_state");
        REQUIRE(time_loaders[0].schema.fields.size() == 4);
        CHECK(time_loaders[0].schema.field("filepath") == nullptr);
    }

    SECTION("CSVIntervalSaveFormat via getSaverInfo") {
        auto interval_savers = registry.getSupportedSaveFormats(DM_DataType::DigitalInterval);
        REQUIRE(interval_savers.size() == 1);

        auto const & info = interval_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalInterval);
        REQUIRE(info.schema.fields.size() == 4);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

TEST_CASE("CSVLoader Line loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVSingleFileLineLoadFormat and CSVMultiFileLineLoadFormat via getLoaderInfo") {
        auto line_loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
        REQUIRE(line_loaders.size() == 2);

        auto const & info = line_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.supports_batch);
        CHECK_FALSE(info.is_directory);

        REQUIRE(info.schema.fields.size() == 6);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * height = info.schema.field("height");
        REQUIRE(height != nullptr);
        CHECK(height->is_optional);
        CHECK(height->min_value == std::optional<double>{1.0});

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK_FALSE(delimiter->is_optional);

        auto const & multi_info = line_loaders[1];
        CHECK(multi_info.format == "csv_multi");
        CHECK(multi_info.data_type == DM_DataType::Line);
        CHECK(multi_info.is_directory);
        CHECK(multi_info.file_filter.empty());
        REQUIRE(multi_info.schema.fields.size() == 7);
        CHECK(multi_info.schema.field("parent_dir") == nullptr);
        for (auto const & field: multi_info.schema.fields) {
            INFO("Checking tooltip for multi-file line loader field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }

    SECTION("CSVSingleFileLineSaveFormat and CSVMultiFileLineSaveFormat via getSaverInfo") {
        auto line_savers = registry.getSupportedSaveFormats(DM_DataType::Line);
        REQUIRE(line_savers.size() == 2);

        auto const & info = line_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.is_directory);
        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const & multi_info = line_savers[1];
        CHECK(multi_info.format == "csv_multi");
        CHECK(multi_info.data_type == DM_DataType::Line);
        CHECK(multi_info.is_directory);
        CHECK(multi_info.file_filter.empty());
        REQUIRE(multi_info.schema.fields.size() == 7);
        CHECK(multi_info.schema.field("parent_dir") == nullptr);
        CHECK(multi_info.schema.field("has_header") != nullptr);
        auto const * pad = multi_info.schema.field("frame_id_padding");
        REQUIRE(pad != nullptr);
        CHECK(pad->min_value == std::optional<double>{1.0});
        CHECK(pad->max_value == std::optional<double>{10.0});
        for (auto const & field: multi_info.schema.fields) {
            INFO("Checking tooltip for multi-file line saver field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

TEST_CASE("CSVLoader Mask RLE loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVMaskRLELoadFormat via getLoaderInfo") {
        auto mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(mask_loaders.size() == 1);

        auto const & info = mask_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK_FALSE(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 6);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * height = info.schema.field("height");
        REQUIRE(height != nullptr);
        CHECK(height->is_optional);
        CHECK(height->min_value == std::optional<double>{1.0});

        auto const * rle_delim = info.schema.field("rle_delimiter");
        REQUIRE(rle_delim != nullptr);
        CHECK_FALSE(rle_delim->is_optional);
        CHECK(rle_delim->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    }

    SECTION("CSVMaskRLESaveFormat via getSaverInfo") {
        auto mask_savers = registry.getSupportedSaveFormats(DM_DataType::Mask);
        REQUIRE(mask_savers.size() == 1);

        auto const & info = mask_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Mask);
        REQUIRE(info.schema.fields.size() == 4);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

TEST_CASE("CSVLoader Points and DLC loader/saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVPointLoadFormat and DLCPointLoadFormat via getLoaderInfo") {
        auto point_loaders = registry.getSupportedLoadFormats(DM_DataType::Points);
        REQUIRE(point_loaders.size() == 2);

        auto const & csv_info = point_loaders[0];
        CHECK(csv_info.format == "csv");
        CHECK(csv_info.data_type == DM_DataType::Points);
        CHECK_FALSE(csv_info.supports_batch);
        REQUIRE(csv_info.schema.fields.size() == 7);
        CHECK(csv_info.schema.field("filepath") == nullptr);
        CHECK(csv_info.schema.field("delimiter") != nullptr);
        CHECK(csv_info.schema.field("column_delim") == nullptr);
        for (auto const & field: csv_info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
        auto const * nan_field = csv_info.schema.field("nan_handling");
        REQUIRE(nan_field != nullptr);
        CHECK(nan_field->type_name == "enum");
        CHECK_FALSE(nan_field->is_optional);

        auto const & dlc_info = point_loaders[1];
        CHECK(dlc_info.format == "dlc_csv");
        CHECK(dlc_info.data_type == DM_DataType::Points);
        CHECK(dlc_info.supports_batch);
        REQUIRE(dlc_info.schema.fields.size() == 6);
        CHECK(dlc_info.schema.field("filepath") == nullptr);
        CHECK(dlc_info.schema.field("all_bodyparts") != nullptr);
        CHECK(dlc_info.schema.field("bodypart") != nullptr);
        for (auto const & field: dlc_info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
        auto const * likelihood = dlc_info.schema.field("likelihood_threshold");
        REQUIRE(likelihood != nullptr);
        CHECK(likelihood->min_value == std::optional<double>{0.0});
    }

    SECTION("CSVPointSaveFormat via getSaverInfo") {
        auto point_savers = registry.getSupportedSaveFormats(DM_DataType::Points);
        REQUIRE(point_savers.size() == 1);

        auto const & info = point_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Points);
        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

TEST_CASE("CSVLoader Tensor loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVTensorLoadFormat via getLoaderInfo") {
        auto tensor_loaders = registry.getSupportedLoadFormats(DM_DataType::Tensor);
        REQUIRE(tensor_loaders.size() == 1);

        auto const & info = tensor_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Tensor);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 2);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    }

    SECTION("CSVTensorSaveFormat via getSaverInfo") {
        auto tensor_savers = registry.getSupportedSaveFormats(DM_DataType::Tensor);
        REQUIRE(tensor_savers.size() == 1);

        auto const & info = tensor_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Tensor);
        REQUIRE(info.schema.fields.size() == 4);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("parent_dir") == nullptr);
        CHECK(info.schema.field("has_header") != nullptr);
        CHECK(info.schema.field("flatten_3d_long_form") != nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * precision = info.schema.field("precision");
        REQUIRE(precision != nullptr);
        CHECK(precision->min_value == std::optional<double>{0.0});
        CHECK(precision->max_value == std::optional<double>{15.0});
    }
}

#ifdef ENABLE_CAPNPROTO
TEST_CASE("CapnProtoFormatLoader Line loader and saver schemas are annotated",
          "[LoaderRegistry][CapnProtoFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CapnProtoFormatLoader>());

    SECTION("CapnProtoLineFormat via getLoaderInfo") {
        auto line_loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
        REQUIRE(line_loaders.size() == 1);

        auto const & info = line_loaders[0];
        CHECK(info.format == "capnp");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.supports_batch);
        CHECK_FALSE(info.is_directory);
        CHECK_FALSE(info.file_filter.empty());
        CHECK(info.schema.fields.empty());
    }

    SECTION("CapnProtoLineFormat via getSaverInfo") {
        auto line_savers = registry.getSupportedSaveFormats(DM_DataType::Line);
        REQUIRE(line_savers.size() == 1);

        auto const & info = line_savers[0];
        CHECK(info.format == "capnp");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.is_directory);
        CHECK_FALSE(info.file_filter.empty());
        CHECK(info.schema.fields.empty());
    }

    SECTION("CapnProtoFormatLoader save and load round-trip honors filepath with empty config") {
        auto const tmp_dir =
                std::filesystem::temp_directory_path() / "whisker_capnp_format_roundtrip_test";
        std::filesystem::remove_all(tmp_dir);

        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex{0}].push_back(Line2D{{1.5f, 2.5f}, {3.5f, 4.5f}});
        input[TimeFrameIndex{7}].push_back(Line2D{{10.0f, 20.0f}, {30.0f, 40.0f}});
        LineData line_data(input);
        line_data.setImageSize(ImageSize{.width = 640, .height = 480});

        auto const capnp_path = (tmp_dir / "nested" / "lines.capnp").string();
        auto const save_res = registry.trySave(
                "capnp", DM_DataType::Line, capnp_path, nlohmann::json::object(), &line_data);
        REQUIRE(save_res.success);
        REQUIRE(std::filesystem::exists(capnp_path));

        auto const load_res = registry.tryLoad(
                "capnp", DM_DataType::Line, capnp_path, nlohmann::json::object());
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<LineData>>(load_res.data);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->getImageSize().width == 640);
        CHECK(loaded->getImageSize().height == 480);
        REQUIRE(loaded->getAtTime(ClockTicks{0}).size() == 1);
        REQUIRE(loaded->getAtTime(ClockTicks{7}).size() == 1);

        std::filesystem::remove_all(tmp_dir);
    }
}
#endif

#ifdef ENABLE_HDF5
TEST_CASE("HDF5FormatLoader exposes path-free annotated schemas for all 7 data types",
          "[LoaderRegistry][HDF5FormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<HDF5FormatLoader>());

    auto const all_hdf5 = registry.getSupportedLoadFormats();
    REQUIRE(all_hdf5.size() == 7);

    for (auto const & info: all_hdf5) {
        INFO("Checking HDF5 schema for: " << info.description);
        CHECK(info.format == "hdf5");
        CHECK_FALSE(info.supports_batch);
        CHECK_FALSE(info.is_directory);
        CHECK(info.file_filter.find("*.h5") != std::string::npos);
        CHECK(info.schema.field("filename") == nullptr);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }

    SECTION("HDF5MaskLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 5);
        REQUIRE(schema.field("width") != nullptr);
        CHECK(schema.field("width")->is_optional);
        CHECK(schema.field("width")->min_value == std::optional<double>{1.0});
        REQUIRE(schema.field("height") != nullptr);
        CHECK(schema.field("height")->is_optional);
        CHECK(schema.field("height")->min_value == std::optional<double>{1.0});
    }

    SECTION("HDF5LineLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 5);
        REQUIRE(schema.field("width") != nullptr);
        CHECK(schema.field("width")->is_optional);
        CHECK(schema.field("width")->min_value == std::optional<double>{1.0});
    }

    SECTION("HDF5DigitalEventLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalEvent);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 8);
        auto const * ch = schema.field("channel");
        REQUIRE(ch != nullptr);
        CHECK(ch->min_value == std::optional<double>{0.0});
        CHECK(ch->max_value == std::optional<double>{15.0});
        auto const * tr = schema.field("transition");
        REQUIRE(tr != nullptr);
        CHECK(tr->type_name == "enum");
        CHECK(tr->allowed_values == std::vector<std::string>{"rising", "falling"});
        auto const * sr = schema.field("sweep_row");
        REQUIRE(sr != nullptr);
        CHECK(sr->min_value == std::optional<double>{0.0});
    }

    SECTION("HDF5DigitalIntervalLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalInterval);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 4);
        auto const * tr = schema.field("transition");
        REQUIRE(tr != nullptr);
        CHECK(tr->type_name == "enum");
        CHECK(tr->allowed_values == std::vector<std::string>{"rising", "falling"});
    }

    SECTION("HDF5AnalogLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::Analog);
        REQUIRE(loaders.size() == 1);
        REQUIRE(loaders[0].schema.fields.size() == 4);
    }

    SECTION("HDF5TimeFrameLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::Time);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 3);
        auto const * tl = schema.field("time_layout");
        REQUIRE(tl != nullptr);
        CHECK(tl->type_name == "enum");
        CHECK(tl->allowed_values == std::vector<std::string>{"identity"});
    }

    SECTION("HDF5MediaLoadFormat via getLoaderInfo") {
        auto loaders = registry.getSupportedLoadFormats(DM_DataType::Media);
        REQUIRE(loaders.size() == 1);
        auto const & schema = loaders[0].schema;
        REQUIRE(schema.fields.size() == 1);
        auto const * dk = schema.field("data_key");
        REQUIRE(dk != nullptr);
        CHECK_FALSE(dk->tooltip.empty());
    }
}
#endif

TEST_CASE("NumpyFormatLoader Tensor loader and saver schemas are annotated",
          "[LoaderRegistry][NumpyFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());

    SECTION("NpyTensorLoadFormat via getLoaderInfo") {
        auto tensor_loaders = registry.getSupportedLoadFormats(DM_DataType::Tensor);
        REQUIRE(tensor_loaders.size() == 1);

        auto const & info = tensor_loaders[0];
        CHECK(info.format == "numpy");
        CHECK(info.data_type == DM_DataType::Tensor);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 1);
        CHECK(info.schema.field("filepath") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * row_type = info.schema.field("row_type");
        REQUIRE(row_type != nullptr);
        CHECK(row_type->type_name == "enum");
        CHECK(row_type->allowed_values == std::vector<std::string>{"ordinal", "time"});
    }

    SECTION("NpyTensorSaveFormat via getSaverInfo") {
        auto tensor_savers = registry.getSupportedSaveFormats(DM_DataType::Tensor);
        REQUIRE(tensor_savers.size() == 1);

        auto const & info = tensor_savers[0];
        CHECK(info.format == "numpy");
        CHECK(info.data_type == DM_DataType::Tensor);
        CHECK_FALSE(info.file_filter.empty());
        CHECK(info.schema.fields.empty());

        auto const schema = getNpyTensorSaverSchema();
        CHECK(schema.fields.empty());
    }
}

#ifdef ENABLE_OPENCV
TEST_CASE("OpenCVFormatLoader Mask loader and saver schemas are annotated",
          "[LoaderRegistry][OpenCVFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<OpenCVFormatLoader>());

    SECTION("ImageMaskLoadFormat via getLoaderInfo") {
        auto mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(mask_loaders.size() == 1);

        auto const & info = mask_loaders[0];
        CHECK(info.format == "image");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK_FALSE(info.supports_batch);
        CHECK(info.is_directory);
        CHECK(info.file_filter.empty());
        REQUIRE(info.schema.fields.size() == 5);
        CHECK(info.schema.field("directory_path") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * threshold = info.schema.field("threshold_value");
        REQUIRE(threshold != nullptr);
        CHECK(threshold->min_value == std::optional<double>{0.0});
        CHECK(threshold->max_value == std::optional<double>{255.0});
    }

    SECTION("ImageMaskSaveFormat via getSaverInfo") {
        auto mask_savers = registry.getSupportedSaveFormats(DM_DataType::Mask);
        REQUIRE(mask_savers.size() == 1);

        auto const & info = mask_savers[0];
        CHECK(info.format == "image");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK(info.is_directory);
        CHECK(info.file_filter.empty());
        REQUIRE(info.schema.fields.size() == 8);
        CHECK(info.schema.field("parent_dir") == nullptr);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * img_fmt = info.schema.field("image_format");
        REQUIRE(img_fmt != nullptr);
        CHECK(img_fmt->type_name == "enum");
        CHECK(img_fmt->allowed_values == std::vector<std::string>{"PNG", "BMP", "TIFF", "JPG"});

        auto const * img_w = info.schema.field("image_width");
        REQUIRE(img_w != nullptr);
        CHECK(img_w->min_value == std::optional<double>{1.0});
    }

    SECTION("OpenCVFormatLoader save and load round-trip honors filepath directory and validates") {
        auto const tmp_dir =
                std::filesystem::temp_directory_path() / "whisker_opencv_format_roundtrip_test";
        std::filesystem::remove_all(tmp_dir);

        MaskData mask_data;
        mask_data.setImageSize(ImageSize{.width = 32, .height = 32});
        mask_data.addAtTime(ClockTicks{2}, Mask2D({{5, 5}, {6, 5}, {7, 5}}), NotifyObservers::No);
        mask_data.addAtTime(ClockTicks{5}, Mask2D({{10, 12}, {11, 12}}), NotifyObservers::No);

        auto const save_res = registry.trySave(
                "image", DM_DataType::Mask, tmp_dir.string(),
                nlohmann::json{{"image_format", "PNG"},
                               {"filename_prefix", "m_"},
                               {"frame_number_padding", 4},
                               {"image_width", 32},
                               {"image_height", 32},
                               {"overwrite_existing", true}},
                &mask_data);
        REQUIRE(save_res.success);
        CHECK(std::filesystem::exists(tmp_dir / "m_0002.png"));
        CHECK(std::filesystem::exists(tmp_dir / "m_0005.png"));

        auto const load_res = registry.tryLoad(
                "image", DM_DataType::Mask, tmp_dir.string(),
                nlohmann::json{{"file_pattern", "*.png"},
                               {"filename_prefix", "m_"},
                               {"threshold_value", 128}});
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<MaskData>>(load_res.data);
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->getAtTime(ClockTicks{2}).size() == 1);
        CHECK(loaded->getAtTime(ClockTicks{2})[0].size() == 3);
        REQUIRE(loaded->getAtTime(ClockTicks{5}).size() == 1);
        CHECK(loaded->getAtTime(ClockTicks{5})[0].size() == 2);

        // Validation rejects invalid enum format, threshold > 255, and image_width < 1
        CHECK_FALSE(registry.trySave("image", DM_DataType::Mask, tmp_dir.string(),
                                     nlohmann::json{{"image_format", "GIF"}}, &mask_data)
                            .success);
        CHECK_FALSE(registry.trySave("image", DM_DataType::Mask, tmp_dir.string(),
                                     nlohmann::json{{"image_width", 0}}, &mask_data)
                            .success);
        CHECK_FALSE(registry.tryLoad("image", DM_DataType::Mask, tmp_dir.string(),
                                     nlohmann::json{{"threshold_value", 300}})
                            .success);

        std::filesystem::remove_all(tmp_dir);
    }
}
#endif

// ============================================================================
// Dynamic getSupportedFormats & UI shell metadata (file_filter / is_directory)
// ============================================================================

TEST_CASE("getSupportedFormats discovers formats dynamically from registered loaders",
          "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<StubLoaderWithInfo>());
    registry.registerLoader(std::make_unique<StubBatchLoader>());
    registry.registerLoader(std::make_unique<CSVLoader>());
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());
#ifdef ENABLE_HDF5
    registry.registerLoader(std::make_unique<HDF5FormatLoader>());
#endif

    SECTION("Custom/non-hardcoded formats are discovered") {
        auto const point_formats = registry.getSupportedFormats(DM_DataType::Points);
        CHECK(std::ranges::find(point_formats, "stub") != point_formats.end());
        CHECK(std::ranges::find(point_formats, "csv") != point_formats.end());
        CHECK(std::ranges::find(point_formats, "dlc_csv") != point_formats.end());

        auto const analog_formats = registry.getSupportedFormats(DM_DataType::Analog);
        CHECK(std::ranges::find(analog_formats, "stub_batch") != analog_formats.end());
        CHECK(std::ranges::find(analog_formats, "csv") != analog_formats.end());

        auto const tensor_formats = registry.getSupportedFormats(DM_DataType::Tensor);
        CHECK(std::ranges::find(tensor_formats, "numpy") != tensor_formats.end());
        CHECK(std::ranges::find(tensor_formats, "csv") != tensor_formats.end());
    }

#ifdef ENABLE_HDF5
    SECTION("Formats supported across multiple data types are discovered via supportsFormat") {
        auto const line_formats = registry.getSupportedFormats(DM_DataType::Line);
        CHECK(std::ranges::find(line_formats, "hdf5") != line_formats.end());
        CHECK(std::ranges::find(line_formats, "csv") != line_formats.end());
    }
#endif

    SECTION("Duplicate formats across loaders and savers are deduplicated") {
        auto const point_formats = registry.getSupportedFormats(DM_DataType::Points);
        auto const csv_count = std::ranges::count(point_formats, "csv");
        CHECK(csv_count == 1);
    }
}

TEST_CASE("All built-in loaders and savers provide valid file_filter or is_directory metadata",
          "[LoaderRegistry]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());
#ifdef ENABLE_CAPNPROTO
    registry.registerLoader(std::make_unique<CapnProtoFormatLoader>());
#endif
#ifdef ENABLE_HDF5
    registry.registerLoader(std::make_unique<HDF5FormatLoader>());
#endif
#ifdef ENABLE_OPENCV
    registry.registerLoader(std::make_unique<OpenCVFormatLoader>());
#endif

    auto const all_loaders = registry.getSupportedLoadFormats();
    REQUIRE(!all_loaders.empty());
    for (auto const & info: all_loaders) {
        INFO("Loader format=" << info.format << " desc=" << info.description);
        if (info.is_directory) {
            CHECK(info.file_filter.empty());
        } else {
            CHECK_FALSE(info.file_filter.empty());
        }
    }

    auto const all_savers = registry.getSupportedSaveFormats();
    REQUIRE(!all_savers.empty());
    for (auto const & info: all_savers) {
        INFO("Saver format=" << info.format << " desc=" << info.description);
        if (info.is_directory) {
            CHECK(info.file_filter.empty());
        } else {
            CHECK_FALSE(info.file_filter.empty());
        }
    }

#ifdef ENABLE_OPENCV
    auto const mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
    auto const img_it = std::ranges::find_if(mask_loaders, [](LoaderInfo const & i) {
        return i.format == "image";
    });
    REQUIRE(img_it != mask_loaders.end());
    CHECK(img_it->is_directory);
#endif
}

TEST_CASE("CSV loader and saver delimiter fields provide allowed_value_labels matching allowed_values",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    auto checkDelimiterFields = [](ParameterSchema const & schema) {
        for (auto const & field: schema.fields) {
            if (field.name == "delimiter" ||
                field.name == "coordinate_delimiter" || field.name == "rle_delimiter" ||
                field.name == "line_delim") {
                INFO("Checking delimiter field: " << field.name);
                CHECK_FALSE(field.allowed_values.empty());
                REQUIRE(field.allowed_value_labels.size() == field.allowed_values.size());
                for (auto const & label: field.allowed_value_labels) {
                    CHECK_FALSE(label.empty());
                }
            }
        }
    };

    for (auto const & info: registry.getSupportedLoadFormats()) {
        checkDelimiterFields(info.schema);
    }
    for (auto const & info: registry.getSupportedSaveFormats()) {
        checkDelimiterFields(info.schema);
    }
}

TEST_CASE("Pilot path-free Format structs round-trip via LoaderRegistry trySave/tryLoad",
          "[LoaderRegistry][Pilot]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());

    auto const tmp_dir =
            std::filesystem::temp_directory_path() / "whisker_pilot_format_roundtrip_test";
    std::filesystem::remove_all(tmp_dir);
    std::filesystem::create_directories(tmp_dir);

    SECTION("NpyTensor save and load with path-free JSON") {
        auto const npy_path = (tmp_dir / "pilot_tensor.npy").string();
        auto const tensor = TensorData::createOrdinal2D(
                {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3, 2, {"x", "y"});

        auto const save_res = registry.trySave(
                "numpy", DM_DataType::Tensor, npy_path, nlohmann::json::object(), &tensor);
        REQUIRE(save_res.success);

        // Reload default (ordinal)
        auto const load_res = registry.tryLoad(
                "numpy", DM_DataType::Tensor, npy_path, nlohmann::json::object());
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<TensorData>>(load_res.data);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->shape() == std::vector<std::size_t>{3, 2});
        CHECK(loaded->rowType() == RowType::Ordinal);

        // Reload with row_type = "time" (no sidecar exists for ordinal tensor)
        auto const time_res = registry.tryLoad(
                "numpy", DM_DataType::Tensor, npy_path, nlohmann::json{{"row_type", "time"}});
        REQUIRE(time_res.success);
        auto loaded_time = std::get<std::shared_ptr<TensorData>>(time_res.data);
        REQUIRE(loaded_time != nullptr);
        CHECK(loaded_time->rowType() == RowType::TimeFrameIndex);

        // Invalid enum string is rejected at JSON parse time
        auto const bad_row_type = registry.tryLoad(
                "numpy", DM_DataType::Tensor, npy_path, nlohmann::json{{"row_type", "invalid"}});
        CHECK_FALSE(bad_row_type.success);
    }

    SECTION("CSVTensor save, load, legacy save_header, and validation") {
        auto const csv_path = (tmp_dir / "pilot_tensor.csv").string();
        auto const tensor = TensorData::createOrdinal2D(
                {1.5f, 2.5f, 3.5f, 4.5f}, 2, 2, {"a", "b"});

        nlohmann::json const save_cfg = {
                {"delimiter", "\t"},
                {"has_header", true},
                {"precision", 3},
        };
        auto const save_res =
                registry.trySave("csv", DM_DataType::Tensor, csv_path, save_cfg, &tensor);
        REQUIRE(save_res.success);

        nlohmann::json const load_cfg = {{"delimiter", "\t"}, {"has_header", true}};
        auto const load_res = registry.tryLoad("csv", DM_DataType::Tensor, csv_path, load_cfg);
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<TensorData>>(load_res.data);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->shape() == std::vector<std::size_t>{2, 2});

        // Canonical "has_header": false round-trip
        auto const no_hdr_path = (tmp_dir / "pilot_tensor_nohdr.csv").string();
        auto const no_hdr_res = registry.trySave(
                "csv", DM_DataType::Tensor, no_hdr_path,
                nlohmann::json{{"delimiter", ","}, {"has_header", false}}, &tensor);
        REQUIRE(no_hdr_res.success);
        auto const reload_no_hdr = registry.tryLoad(
                "csv", DM_DataType::Tensor, no_hdr_path,
                nlohmann::json{{"delimiter", ","}, {"has_header", false}});
        REQUIRE(reload_no_hdr.success);

        // Validation catches out-of-range precision and invalid delimiter
        auto const bad_prec = registry.trySave(
                "csv", DM_DataType::Tensor, csv_path, nlohmann::json{{"precision", 99}}, &tensor);
        CHECK_FALSE(bad_prec.success);

        auto const bad_delim = registry.tryLoad(
                "csv", DM_DataType::Tensor, csv_path, nlohmann::json{{"delimiter", ""}});
        CHECK_FALSE(bad_delim.success);
    }

    SECTION("CSVAnalog save, load, headerless save, and validation") {
        auto const csv_path = (tmp_dir / "pilot_analog.csv").string();
        std::vector<float> const vals = {10.25f, 20.5f, 30.75f};
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{5}};
        AnalogTimeSeries const analog(vals, times);

        nlohmann::json const save_cfg = {
                {"delimiter", ";"},
                {"line_delim", "\n"},
                {"has_header", true},
                {"header", "T;V"},
                {"precision", 2},
        };
        auto const save_res =
                registry.trySave("csv", DM_DataType::Analog, csv_path, save_cfg, &analog);
        REQUIRE(save_res.success);

        nlohmann::json const load_cfg = {
                {"delimiter", ";"},
                {"has_header", true},
                {"single_column_format", false},
                {"time_column", 0},
                {"data_column", 1},
        };
        auto const load_res = registry.tryLoad("csv", DM_DataType::Analog, csv_path, load_cfg);
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<AnalogTimeSeries>>(load_res.data);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->getNumSamples() == 3);

        // Canonical "has_header": false round-trip
        auto const no_hdr_path = (tmp_dir / "pilot_analog_nohdr.csv").string();
        auto const no_hdr_res = registry.trySave(
                "csv", DM_DataType::Analog, no_hdr_path,
                nlohmann::json{{"delimiter", ","}, {"has_header", false}}, &analog);
        REQUIRE(no_hdr_res.success);

        // Validation catches negative column index
        auto const bad_col = registry.tryLoad(
                "csv", DM_DataType::Analog, csv_path,
                nlohmann::json{{"single_column_format", false}, {"time_column", -1}});
        CHECK_FALSE(bad_col.success);
    }

    SECTION("CSVEvent single-file and csv_multi directory round-trip, headerless save, and validation") {
        auto const csv_path = (tmp_dir / "pilot_events.csv").string();
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex{5}, TimeFrameIndex{100}, TimeFrameIndex{420}};
        DigitalEventSeries const events(times);

        nlohmann::json const save_cfg = {
                {"delimiter", ","},
                {"line_delim", "\r\n"},
                {"has_header", true},
                {"header", "EventTime"},
                {"precision", 3},
        };
        auto const save_res =
                registry.trySave("csv", DM_DataType::DigitalEvent, csv_path, save_cfg, &events);
        REQUIRE(save_res.success);

        nlohmann::json const load_cfg = {
                {"delimiter", ","},
                {"has_header", true},
                {"event_column", 0},
        };
        auto const load_res =
                registry.tryLoad("csv", DM_DataType::DigitalEvent, csv_path, load_cfg);
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<DigitalEventSeries>>(load_res.data);
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 3);
        for (std::size_t i = 0; i < times.size(); ++i) {
            CHECK(loaded->getStoredEvent(i) == times[i]);
        }

        // Headerless saves for multi-file directory load
        auto const multi_dir = tmp_dir / "multi_events";
        std::filesystem::create_directories(multi_dir);
        auto const f1 = (multi_dir / "ch_a.csv").string();
        auto const f2 = (multi_dir / "ch_b.csv").string();
        DigitalEventSeries const events_b({TimeFrameIndex{10}, TimeFrameIndex{20}});

        REQUIRE(registry.trySave("csv", DM_DataType::DigitalEvent, f1,
                                 nlohmann::json{{"has_header", false}}, &events)
                        .success);
        REQUIRE(registry.trySave("csv", DM_DataType::DigitalEvent, f2,
                                 nlohmann::json{{"has_header", false}}, &events_b)
                        .success);

        // Multi-file batch load via format "csv_multi" with pure path-free JSON (no multi_file key)
        auto const batch_res = registry.tryLoadBatch(
                "csv_multi", DM_DataType::DigitalEvent, multi_dir.string(),
                nlohmann::json{{"delimiter", ","}, {"has_header", false}, {"event_column", 0}});
        REQUIRE(batch_res.success);
        REQUIRE(batch_res.results.size() == 2);
        auto loaded_a = std::get<std::shared_ptr<DigitalEventSeries>>(batch_res.results[0].data);
        auto loaded_b = std::get<std::shared_ptr<DigitalEventSeries>>(batch_res.results[1].data);
        REQUIRE(loaded_a != nullptr);
        REQUIRE(loaded_b != nullptr);
        CHECK(loaded_a->size() == 3);
        CHECK(loaded_b->size() == 2);

        // Validation catches negative event_column, invalid precision, and empty delimiter
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::DigitalEvent, csv_path,
                                     nlohmann::json{{"event_column", -1}})
                            .success);
        CHECK_FALSE(registry.trySave("csv", DM_DataType::DigitalEvent, csv_path,
                                     nlohmann::json{{"precision", 99}}, &events)
                            .success);
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::DigitalEvent, csv_path,
                                     nlohmann::json{{"delimiter", ""}})
                            .success);
    }

    SECTION("CSVInterval round-trip, start/end columns, headerless save, csv_binary_state, and validation") {
        auto const csv_path = (tmp_dir / "pilot_intervals.csv").string();
        std::vector<TimeFrameInterval> const intervals = {
                {TimeFrameIndex{10}, TimeFrameIndex{25}},
                {TimeFrameIndex{50}, TimeFrameIndex{75}},
                {TimeFrameIndex{100}, TimeFrameIndex{150}},
        };
        DigitalIntervalSeries const series(intervals);

        nlohmann::json const save_cfg = {
                {"delimiter", "\t"},
                {"line_delim", "\r\n"},
                {"has_header", true},
                {"header", "Start\tEnd"},
        };
        REQUIRE(registry.trySave("csv", DM_DataType::DigitalInterval, csv_path, save_cfg, &series)
                        .success);

        nlohmann::json const load_cfg = {
                {"delimiter", "\t"},
                {"has_header", true},
                {"start_column", 0},
                {"end_column", 1},
        };
        auto const load_res =
                registry.tryLoad("csv", DM_DataType::DigitalInterval, csv_path, load_cfg);
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<DigitalIntervalSeries>>(load_res.data);
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->size() == 3);
        for (std::size_t i = 0; i < intervals.size(); ++i) {
            CHECK(loaded->getStoredInterval(i).start == intervals[i].start);
            CHECK(loaded->getStoredInterval(i).end == intervals[i].end);
        }

        // Non-default start_column/end_column work directly via CSVIntervalLoadFormat (fixes legacy bug)
        auto const custom_cols_path = (tmp_dir / "custom_cols_intervals.csv").string();
        {
            std::ofstream f(custom_cols_path);
            f << "Meta,End,Start\r\nx,25,10\r\ny,75,50\r\n";
        }
        auto const custom_res = registry.tryLoad(
                "csv", DM_DataType::DigitalInterval, custom_cols_path,
                nlohmann::json{{"delimiter", ","},
                               {"has_header", true},
                               {"start_column", 2},
                               {"end_column", 1}});
        REQUIRE(custom_res.success);
        auto custom_loaded = std::get<std::shared_ptr<DigitalIntervalSeries>>(custom_res.data);
        REQUIRE(custom_loaded != nullptr);
        REQUIRE(custom_loaded->size() == 2);
        CHECK(custom_loaded->getStoredInterval(0).start == TimeFrameIndex{10});
        CHECK(custom_loaded->getStoredInterval(0).end == TimeFrameIndex{25});

        // Headerless save & load round-trip
        auto const no_hdr_path = (tmp_dir / "nohdr_intervals.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::DigitalInterval, no_hdr_path,
                                 nlohmann::json{{"has_header", false}}, &series)
                        .success);
        auto const no_hdr_load = registry.tryLoad(
                "csv", DM_DataType::DigitalInterval, no_hdr_path,
                nlohmann::json{{"has_header", false}});
        REQUIRE(no_hdr_load.success);
        CHECK(std::get<std::shared_ptr<DigitalIntervalSeries>>(no_hdr_load.data)->size() == 3);

        // Validation catches negative column index and empty delimiter
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::DigitalInterval, csv_path,
                                     nlohmann::json{{"start_column", -1}})
                            .success);
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::DigitalInterval, csv_path,
                                     nlohmann::json{{"delimiter", ""}})
                            .success);

        // Multi-column binary-state DigitalInterval and TimeFrame via format "csv_binary_state"
        auto const bin_path = (tmp_dir / "binary_state.tsv").string();
        {
            std::ofstream f(bin_path);
            f << "preamble\n";
            f << "Time\tch0\tch1\n";
            f << "0.0\t0.0\t1.0\n";
            f << "1.0\t1.0\t1.0\n";
            f << "2.0\t1.0\t0.0\n";
            f << "3.0\t0.0\t0.0\n";
        }
        auto const bin_res = registry.tryLoad(
                "csv_binary_state", DM_DataType::DigitalInterval, bin_path,
                nlohmann::json{{"header_lines_to_skip", 1},
                               {"time_column", 0},
                               {"data_column", 1},
                               {"delimiter", "\t"},
                               {"binary_threshold", 0.5}});
        REQUIRE(bin_res.success);
        auto bin_loaded = std::get<std::shared_ptr<DigitalIntervalSeries>>(bin_res.data);
        REQUIRE(bin_loaded != nullptr);
        REQUIRE(bin_loaded->size() == 1);
        CHECK(bin_loaded->getStoredInterval(0).start == TimeFrameIndex{1});
        CHECK(bin_loaded->getStoredInterval(0).end == TimeFrameIndex{2});

        auto const tf_res = registry.tryLoad(
                "csv_binary_state", DM_DataType::Time, bin_path,
                nlohmann::json{{"header_lines_to_skip", 1},
                               {"time_column", 0},
                               {"delimiter", "\t"},
                               {"sampling_rate", 10.0}});
        REQUIRE(tf_res.success);
        auto tf_loaded = std::get<std::shared_ptr<TimeFrame>>(tf_res.data);
        REQUIRE(tf_loaded != nullptr);
        CHECK(tf_loaded->getTotalFrameCount() == 4);

        // Format alias "multi_column_binary" also routes through CSVLoader
        auto const tf_alias_res = registry.tryLoad(
                "multi_column_binary", DM_DataType::Time, bin_path,
                nlohmann::json{{"header_lines_to_skip", 1},
                               {"time_column", 0},
                               {"delimiter", "\t"},
                               {"sampling_rate", 10.0}});
        REQUIRE(tf_alias_res.success);
        auto tf_alias_loaded = std::get<std::shared_ptr<TimeFrame>>(tf_alias_res.data);
        REQUIRE(tf_alias_loaded != nullptr);
        CHECK(tf_alias_loaded->getTotalFrameCount() == 4);
    }

    SECTION("CSVLine single-file and csv_multi directory round-trip and validation") {
        std::map<TimeFrameIndex, std::vector<Line2D>> input;
        input[TimeFrameIndex{0}].push_back(Line2D{{1.5f, 2.5f}, {3.5f, 4.5f}});
        input[TimeFrameIndex{12}].push_back(Line2D{{10.0f, 20.0f}, {30.0f, 40.0f}});
        LineData const line_data(input);

        // Single-file save & load with path-free JSON
        auto const single_path = (tmp_dir / "pilot_lines.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Line, single_path,
                                 nlohmann::json{{"delimiter", ";"},
                                                {"line_delim", "\r\n"},
                                                {"has_header", true},
                                                {"header", "Frame,X,Y"},
                                                {"precision", 2}},
                                 &line_data)
                        .success);

        auto const single_res = registry.tryLoad(
                "csv", DM_DataType::Line, single_path,
                nlohmann::json{{"delimiter", ","},
                               {"coordinate_delimiter", ";"},
                               {"has_header", true},
                               {"width", 640},
                               {"height", 480}});
        REQUIRE(single_res.success);
        auto single_loaded = std::get<std::shared_ptr<LineData>>(single_res.data);
        REQUIRE(single_loaded != nullptr);
        CHECK(single_loaded->getImageSize().width == 640);
        CHECK(single_loaded->getImageSize().height == 480);
        CHECK(single_loaded->getAtTime(ClockTicks{0}).size() == 1);
        CHECK(single_loaded->getAtTime(ClockTicks{12}).size() == 1);

        // Multi-file save & load via "csv_multi" with pure path-free JSON (uses filepath directly as dir)
        auto const multi_dir = (tmp_dir / "pilot_lines_multi").string();
        REQUIRE(registry.trySave("csv_multi", DM_DataType::Line, multi_dir,
                                 nlohmann::json{{"delimiter", "\t"},
                                                {"line_delim", "\r\n"},
                                                {"has_header", true},
                                                {"header", "X\tY"},
                                                {"precision", 2},
                                                {"frame_id_padding", 6},
                                                {"overwrite_existing", true}},
                                 &line_data)
                        .success);
        CHECK(std::filesystem::exists(std::filesystem::path(multi_dir) / "000000.csv"));
        CHECK(std::filesystem::exists(std::filesystem::path(multi_dir) / "000012.csv"));

        auto const multi_res = registry.tryLoad(
                "csv_multi", DM_DataType::Line, multi_dir,
                nlohmann::json{{"delimiter", "\t"},
                               {"x_column", 0},
                               {"y_column", 1},
                               {"has_header", true}});
        REQUIRE(multi_res.success);
        auto multi_loaded = std::get<std::shared_ptr<LineData>>(multi_res.data);
        REQUIRE(multi_loaded != nullptr);
        CHECK(multi_loaded->getAtTime(ClockTicks{0}).size() == 1);
        CHECK(multi_loaded->getAtTime(ClockTicks{12}).size() == 1);

        // Validation checks
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::Line, single_path,
                                     nlohmann::json{{"height", 0}})
                            .success);
        CHECK_FALSE(registry.tryLoad("csv_multi", DM_DataType::Line, multi_dir,
                                     nlohmann::json{{"x_column", -1}})
                            .success);
        CHECK_FALSE(registry.trySave("csv_multi", DM_DataType::Line, multi_dir,
                                     nlohmann::json{{"frame_id_padding", 0}}, &line_data)
                            .success);
        CHECK_FALSE(registry.trySave("csv", DM_DataType::Line, single_path,
                                     nlohmann::json{{"precision", 99}}, &line_data)
                            .success);
    }

    SECTION("CSVMaskRLE round-trip, legacy save_header, and validation") {
        MaskData mask_data;
        mask_data.addAtTime(ClockTicks{2}, Mask2D({{10, 5}, {11, 5}, {12, 5}}), NotifyObservers::No);
        mask_data.addAtTime(ClockTicks{9}, Mask2D({{1, 2}, {2, 2}, {4, 7}}), NotifyObservers::No);

        auto const mask_path = (tmp_dir / "pilot_masks.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Mask, mask_path,
                                 nlohmann::json{{"delimiter", "\t"},
                                                {"rle_delimiter", ";"},
                                                {"has_header", true},
                                                {"header", "Frame\tRLE"}},
                                 &mask_data)
                        .success);

        auto const load_res = registry.tryLoad(
                "csv", DM_DataType::Mask, mask_path,
                nlohmann::json{{"delimiter", "\t"},
                               {"rle_delimiter", ";"},
                               {"has_header", true},
                               {"width", 640},
                               {"height", 480}});
        REQUIRE(load_res.success);
        auto loaded = std::get<std::shared_ptr<MaskData>>(load_res.data);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->getImageSize().width == 640);
        CHECK(loaded->getImageSize().height == 480);
        REQUIRE(loaded->getAtTime(ClockTicks{2}).size() == 1);
        CHECK(loaded->getAtTime(ClockTicks{2})[0].size() == 3);
        REQUIRE(loaded->getAtTime(ClockTicks{9}).size() == 1);
        CHECK(loaded->getAtTime(ClockTicks{9})[0].size() == 3);

        // Headerless save & load round-trip
        auto const no_hdr_path = (tmp_dir / "pilot_masks_nohdr.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Mask, no_hdr_path,
                                 nlohmann::json{{"has_header", false}}, &mask_data)
                        .success);
        auto const no_hdr_res = registry.tryLoad(
                "csv", DM_DataType::Mask, no_hdr_path, nlohmann::json{{"has_header", false}});
        REQUIRE(no_hdr_res.success);

        // Validation catches height < 1 and empty rle_delimiter
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::Mask, mask_path,
                                     nlohmann::json{{"height", 0}})
                            .success);
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::Mask, mask_path,
                                     nlohmann::json{{"rle_delimiter", ""}})
                            .success);
    }

    SECTION("CSVPoint round-trip, nan_handling fix, delimiter, and validation") {
        float const nan_val = std::numeric_limits<float>::quiet_NaN();
        std::map<TimeFrameIndex, Point2D<float>> pts;
        pts[TimeFrameIndex{0}] = Point2D<float>{nan_val, 5.0f};
        pts[TimeFrameIndex{1}] = Point2D<float>{10.5f, 20.25f};
        pts[TimeFrameIndex{2}] = Point2D<float>{30.0f, 40.0f};
        PointData const point_data(pts);

        // Save with nan_handling = Include (previously ignored in CSVLoader::savePointDataCSV)
        auto const pt_path = (tmp_dir / "pilot_points.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Points, pt_path,
                                 nlohmann::json{{"delimiter", "\t"},
                                                {"line_delim", "\r\n"},
                                                {"has_header", true},
                                                {"header", "frame\tx\ty"},
                                                {"nan_handling", "Include"}},
                                 &point_data)
                        .success);

        auto const include_res = registry.tryLoad(
                "csv", DM_DataType::Points, pt_path,
                nlohmann::json{{"delimiter", "\t"},
                               {"nan_handling", "Include"},
                               {"width", 640},
                               {"height", 480}});
        REQUIRE(include_res.success);
        auto loaded_include = std::get<std::shared_ptr<PointData>>(include_res.data);
        REQUIRE(loaded_include != nullptr);
        CHECK(loaded_include->getImageSize().width == 640);
        CHECK(loaded_include->getImageSize().height == 480);
        CHECK(loaded_include->getAtTime(ClockTicks{0}).size() == 1);
        CHECK(std::isnan(loaded_include->getAtTime(ClockTicks{0})[0].x));
        CHECK(loaded_include->getAtTime(ClockTicks{1}).size() == 1);

        // Default nan_handling skips NaN row
        auto const skip_res = registry.tryLoad(
                "csv", DM_DataType::Points, pt_path,
                nlohmann::json{{"delimiter", "\t"}});
        REQUIRE(skip_res.success);
        auto loaded_skip = std::get<std::shared_ptr<PointData>>(skip_res.data);
        REQUIRE(loaded_skip != nullptr);
        CHECK(loaded_skip->getAtTime(ClockTicks{0}).empty());
        CHECK(loaded_skip->getAtTime(ClockTicks{1}).size() == 1);
        CHECK(loaded_skip->getAtTime(ClockTicks{2}).size() == 1);

        // Validation catches negative columns and negative likelihood_threshold
        CHECK_FALSE(registry.tryLoad("csv", DM_DataType::Points, pt_path,
                                     nlohmann::json{{"frame_column", -1}})
                            .success);
        CHECK_FALSE(registry.tryLoad("dlc_csv", DM_DataType::Points, pt_path,
                                     nlohmann::json{{"likelihood_threshold", -0.5f}})
                            .success);
    }

    SECTION("All CSV loader and saver schemas are 100% path-free") {
        auto checkPathFree = [](ParameterSchema const & schema) {
            CHECK(schema.field("filepath") == nullptr);
            CHECK(schema.field("file_path") == nullptr);
            CHECK(schema.field("filename") == nullptr);
            CHECK(schema.field("parent_dir") == nullptr);
            CHECK(schema.field("directory_path") == nullptr);
            CHECK(schema.field("save_header") == nullptr);
        };
        for (auto const & info: registry.getSupportedLoadFormats()) {
            INFO("Checking path-free CSV loader: " << info.format << " (" << info.description << ")");
            checkPathFree(info.schema);
        }
        for (auto const & info: registry.getSupportedSaveFormats()) {
            INFO("Checking path-free CSV saver: " << info.format << " (" << info.description << ")");
            checkPathFree(info.schema);
        }
    }

    std::filesystem::remove_all(tmp_dir);
}

TEST_CASE("All registered LoaderInfo and SaverInfo schemas in LoaderRegistry are path-free and annotated",
          "[LoaderRegistry][IO][Smoke]") {
    registerAllLoaders();
    auto const & registry = LoaderRegistry::getInstance();

    auto checkSchema = [](auto & self, ParameterSchema const & schema, std::string const & label) -> void {
        INFO(label);
        CHECK(schema.field("filepath") == nullptr);
        CHECK(schema.field("file_path") == nullptr);
        CHECK(schema.field("filename") == nullptr);
        CHECK(schema.field("parent_dir") == nullptr);
        CHECK(schema.field("directory_path") == nullptr);
        CHECK(schema.field("save_header") == nullptr);
        for (auto const & field: schema.fields) {
            INFO(label << " field=" << field.name);
            CHECK_FALSE(field.tooltip.empty());
            if (field.nested_schema) {
                self(self, *field.nested_schema, label + "." + field.name);
            }
        }
    };

    auto const loaders = registry.getSupportedLoadFormats();
    auto const savers = registry.getSupportedSaveFormats();
    REQUIRE_FALSE(loaders.empty());
    REQUIRE_FALSE(savers.empty());

    for (auto const & info: loaders) {
        checkSchema(checkSchema, info.schema, "Loader[" + info.format + " / " + info.description + "]");
    }
    for (auto const & info: savers) {
        checkSchema(checkSchema, info.schema, "Saver[" + info.format + " / " + info.description + "]");
    }
}

TEST_CASE("Binary and Filename TimeFrame loaders work via LoaderRegistry",
          "[LoaderRegistry][TimeFrame][Binary][Filename]") {
    LoaderRegistry registry;
    registerInternalLoaders(registry);

    auto const tmp_dir = std::filesystem::temp_directory_path() / "whisker_timeframe_registry_test";
    std::filesystem::remove_all(tmp_dir);
    std::filesystem::create_directories(tmp_dir);

    SECTION("Binary TTL edge TimeFrame (binary & uint16)") {
        auto const bin_path = (tmp_dir / "ttl_clock.bin").string();
        {
            std::ofstream f(bin_path, std::ios::binary);
            std::vector<char> const header(8, 0);
            f.write(header.data(), static_cast<std::streamsize>(header.size()));
            // Bit 1: low(0), high(1,2), low(3), high(4), low(5) -> rising at 1, 4; falling at 3, 5
            std::vector<uint16_t> const words = {0, 2, 2, 0, 2, 0};
            f.write(reinterpret_cast<char const *>(words.data()),
                    static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
        }

        auto const rising = registry.tryLoad(
                "uint16", DM_DataType::Time, bin_path,
                nlohmann::json{{"header_size", 8}, {"channel", 1}, {"transition", "rising"}});
        REQUIRE(rising.success);
        auto tf = std::get<std::shared_ptr<TimeFrame>>(rising.data);
        REQUIRE(tf != nullptr);
        REQUIRE(tf->getTotalFrameCount() == 2);
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{0}) == ClockTicks{1});
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{1}) == ClockTicks{4});

        auto const falling = registry.tryLoad(
                "binary", DM_DataType::Time, bin_path,
                nlohmann::json{{"header_size", 8}, {"channel", 1}, {"transition", "falling"}});
        REQUIRE(falling.success);
        auto tf_fall = std::get<std::shared_ptr<TimeFrame>>(falling.data);
        REQUIRE(tf_fall != nullptr);
        REQUIRE(tf_fall->getTotalFrameCount() == 2);
        CHECK(tf_fall->getTimeAtIndex(TimeFrameIndex{0}) == ClockTicks{3});
        CHECK(tf_fall->getTimeAtIndex(TimeFrameIndex{1}) == ClockTicks{5});

        // Validation catches out-of-range channel and invalid transition
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::Time, bin_path,
                                     nlohmann::json{{"channel", 16}})
                            .success);
        CHECK_FALSE(registry.tryLoad("binary", DM_DataType::Time, bin_path,
                                     nlohmann::json{{"transition", "both"}})
                            .success);
    }

    SECTION("Binary length identity TimeFrame (uint16_length & binary_length)") {
        auto const bin_path = (tmp_dir / "length_clock.bin").string();
        {
            std::ofstream f(bin_path, std::ios::binary);
            std::vector<char> const header(4, 0);
            f.write(header.data(), static_cast<std::streamsize>(header.size()));
            std::vector<uint16_t> const words = {10, 20, 30, 40, 50};
            f.write(reinterpret_cast<char const *>(words.data()),
                    static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
        }

        auto const res = registry.tryLoad(
                "uint16_length", DM_DataType::Time, bin_path,
                nlohmann::json{{"header_size", 4}});
        REQUIRE(res.success);
        auto tf = std::get<std::shared_ptr<TimeFrame>>(res.data);
        REQUIRE(tf != nullptr);
        REQUIRE(tf->getTotalFrameCount() == 5);
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{0}) == ClockTicks{0});
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{4}) == ClockTicks{4});

        // Empty config defaults cleanly (0 header, 2-byte words)
        auto const default_res = registry.tryLoad(
                "binary_length", DM_DataType::Time, bin_path, nlohmann::json::object());
        REQUIRE(default_res.success);
        auto tf_def = std::get<std::shared_ptr<TimeFrame>>(default_res.data);
        REQUIRE(tf_def != nullptr);
        CHECK(tf_def->getTotalFrameCount() == 7);// 4 header bytes + 10 data bytes = 7 uint16s

        // Validation rejects invalid data_type_bytes
        CHECK_FALSE(registry.tryLoad("uint16_length", DM_DataType::Time, bin_path,
                                     nlohmann::json{{"data_type_bytes", 3}})
                            .success);
    }

    SECTION("Filename regex TimeFrame (filename)") {
        auto const img_dir = tmp_dir / "images";
        std::filesystem::create_directories(img_dir);
        for (char const * name: {"frame_001.jpg", "frame_005.jpg", "frame_010.jpg", "notes.txt"}) {
            std::ofstream f(img_dir / name);
            f << "x";
        }

        auto const res = registry.tryLoad(
                "filename", DM_DataType::Time, img_dir.string(),
                nlohmann::json{{"file_extension", ".jpg"},
                               {"regex_pattern", R"(frame_(\d+)\.jpg)"},
                               {"mode", "found_values"},
                               {"sort_ascending", true}});
        REQUIRE(res.success);
        auto tf = std::get<std::shared_ptr<TimeFrame>>(res.data);
        REQUIRE(tf != nullptr);
        REQUIRE(tf->getTotalFrameCount() == 3);
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{0}) == ClockTicks{1});
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{1}) == ClockTicks{5});
        CHECK(tf->getTimeAtIndex(TimeFrameIndex{2}) == ClockTicks{10});

        auto const dense = registry.tryLoad(
                "filename", DM_DataType::Time, img_dir.string(),
                nlohmann::json{{"file_extension", ".jpg"},
                               {"regex_pattern", R"(frame_(\d+)\.jpg)"},
                               {"mode", "zero_to_max"}});
        REQUIRE(dense.success);
        auto tf_dense = std::get<std::shared_ptr<TimeFrame>>(dense.data);
        REQUIRE(tf_dense != nullptr);
        CHECK(tf_dense->getTotalFrameCount() == 11);// 0..10

        // Validation catches invalid mode and missing directory
        CHECK_FALSE(registry.tryLoad("filename", DM_DataType::Time, img_dir.string(),
                                     nlohmann::json{{"mode", "invalid_mode"}})
                            .success);
        CHECK_FALSE(registry.tryLoad("filename", DM_DataType::Time, (tmp_dir / "missing").string(),
                                     nlohmann::json::object())
                            .success);
    }

    std::filesystem::remove_all(tmp_dir);
}

TEST_CASE("LoaderRegistry dry-run validateLoadConfig and validateSaveConfig across formats",
          "[LoaderRegistry][IO][validation]") {
    auto const & registry = LoaderRegistry::getInstance();

    SECTION("Rejects non-object config and unsupported formats") {
        auto const bad_type = registry.validateLoadConfig(
                "csv", DM_DataType::Points, nlohmann::json::array({1, 2}));
        REQUIRE(bad_type.has_value());

        auto const bad_save_type = registry.validateSaveConfig(
                "csv", DM_DataType::Points, nlohmann::json(42));
        REQUIRE(bad_save_type.has_value());

        auto const unknown_load = registry.validateLoadConfig(
                "no_such_format", DM_DataType::Analog, nlohmann::json::object());
        REQUIRE(unknown_load.has_value());
        CHECK(unknown_load->find("no_such_format") != std::string::npos);

        auto const unknown_save = registry.validateSaveConfig(
                "no_such_format", DM_DataType::Analog, nlohmann::json::object());
        REQUIRE(unknown_save.has_value());
        CHECK(unknown_save->find("no_such_format") != std::string::npos);
    }

    SECTION("CSV load and save validation") {
        // Valid loads across types/layouts
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::Points,
                                    nlohmann::json{{"csv_layout", "simple"},
                                                   {"frame_column", 0},
                                                   {"x_column", 1},
                                                   {"y_column", 2}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "dlc_csv", DM_DataType::Points,
                                    nlohmann::json{{"likelihood_threshold", 0.5}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::Line, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv_multi", DM_DataType::Line, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::Analog, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::DigitalEvent, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv_multi", DM_DataType::DigitalEvent, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::DigitalInterval, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv_binary_state", DM_DataType::Time,
                                    nlohmann::json{{"header_lines_to_skip", 0},
                                                   {"time_column", 0},
                                                   {"delimiter", ","}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::Mask, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "csv", DM_DataType::Tensor, nlohmann::json::object())
                            .has_value());

        // Invalid loads caught without touching disk
        CHECK(registry.validateLoadConfig(
                              "csv", DM_DataType::Points,
                              nlohmann::json{{"frame_column", -1}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "csv", DM_DataType::Analog,
                              nlohmann::json{{"has_header", "not_a_bool"}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "csv_binary_state", DM_DataType::Time,
                              nlohmann::json{{"header_lines_to_skip", -5}})
                      .has_value());

        // Valid saves
        CHECK_FALSE(registry.validateSaveConfig(
                                    "csv", DM_DataType::Analog,
                                    nlohmann::json{{"save_header", true}, {"precision", 2}})
                            .has_value());
        CHECK_FALSE(registry.validateSaveConfig(
                                    "csv", DM_DataType::Points,
                                    nlohmann::json{{"save_header", true}, {"precision", 2}})
                            .has_value());
        CHECK_FALSE(registry.validateSaveConfig(
                                    "csv", DM_DataType::Line,
                                    nlohmann::json{{"save_type", "single"}})
                            .has_value());
        CHECK_FALSE(registry.validateSaveConfig(
                                    "csv", DM_DataType::Line,
                                    nlohmann::json{{"save_type", "multi"}})
                            .has_value());

        // Invalid saves
        CHECK(registry.validateSaveConfig(
                              "csv", DM_DataType::Line,
                              nlohmann::json{{"save_type", "invalid_mode"}})
                      .has_value());
        CHECK(registry.validateSaveConfig(
                              "csv", DM_DataType::Analog,
                              nlohmann::json{{"precision", -1}})
                      .has_value());
        CHECK(registry.validateSaveConfig(
                              "csv_binary_state", DM_DataType::Time, nlohmann::json::object())
                      .has_value());
        CHECK(registry.validateSaveConfig(
                              "dlc_csv", DM_DataType::Points, nlohmann::json::object())
                      .has_value());
    }

    SECTION("Binary and BinaryLength load validation and read-only save rejection") {
        CHECK_FALSE(registry.validateLoadConfig(
                                    "binary", DM_DataType::Analog,
                                    nlohmann::json{{"header_size", 0}, {"num_channels", 2}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "uint16", DM_DataType::DigitalEvent,
                                    nlohmann::json{{"channel", 1}, {"header_size", 14}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "binary", DM_DataType::Time,
                                    nlohmann::json{{"header_size_bytes", 14},
                                                   {"channel", 1},
                                                   {"transition_type", "falling"}})
                            .has_value());
        CHECK_FALSE(registry.validateLoadConfig(
                                    "uint16_length", DM_DataType::Time,
                                    nlohmann::json{{"header_size_bytes", 4}, {"data_type_bytes", 2}})
                            .has_value());

        // Invalid binary configs
        CHECK(registry.validateLoadConfig(
                              "binary", DM_DataType::Analog,
                              nlohmann::json{{"num_channels", 0}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "uint16", DM_DataType::DigitalEvent,
                              nlohmann::json{{"channel", -1}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "uint16_length", DM_DataType::Time,
                              nlohmann::json{{"data_type_bytes", 3}})
                      .has_value());

        // Saving is unsupported for binary Analog/Time
        CHECK(registry.validateSaveConfig("binary", DM_DataType::Analog, nlohmann::json::object())
                      .has_value());
        CHECK(registry.validateSaveConfig("uint16_length", DM_DataType::Time, nlohmann::json::object())
                      .has_value());
    }

    SECTION("FilenameTimeFrame load validation and read-only save rejection") {
        CHECK_FALSE(registry.validateLoadConfig(
                                    "filename", DM_DataType::Time,
                                    nlohmann::json{{"file_extension", ".jpg"},
                                                   {"regex_pattern", R"(frame_(\d+)\.jpg)"},
                                                   {"mode", "found_values"}})
                            .has_value());

        CHECK(registry.validateLoadConfig(
                              "filename", DM_DataType::Time,
                              nlohmann::json{{"mode", "not_a_mode"}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "filename", DM_DataType::Time,
                              nlohmann::json{{"regex_pattern", ""}})
                      .has_value());
        CHECK(registry.validateLoadConfig(
                              "filename", DM_DataType::Time,
                              nlohmann::json{{"regex_pattern", "([unclosed"}})
                      .has_value());
        CHECK(registry.validateSaveConfig("filename", DM_DataType::Time, nlohmann::json::object())
                      .has_value());
    }

    SECTION("Numpy load and save validation") {
        CHECK_FALSE(registry.validateLoadConfig("numpy", DM_DataType::Tensor, nlohmann::json::object())
                            .has_value());
        CHECK_FALSE(registry.validateSaveConfig("numpy", DM_DataType::Tensor, nlohmann::json::object())
                            .has_value());
    }

    if (registry.isFormatSupported("hdf5", DM_DataType::Mask)) {
        SECTION("HDF5 load validation and read-only save rejection") {
            CHECK_FALSE(registry.validateLoadConfig(
                                        "hdf5", DM_DataType::Mask,
                                        nlohmann::json{{"frame_key", "frames"},
                                                       {"x_key", "x"},
                                                       {"y_key", "y"},
                                                       {"width", 640},
                                                       {"height", 480}})
                                .has_value());
            CHECK_FALSE(registry.validateLoadConfig(
                                        "hdf5", DM_DataType::DigitalEvent,
                                        nlohmann::json{{"data_key", "ttl"}, {"channel", 0}})
                                .has_value());
            CHECK_FALSE(registry.validateLoadConfig(
                                        "hdf5", DM_DataType::Analog,
                                        nlohmann::json{{"time_key", "t"}, {"value_key", "v"}})
                                .has_value());
            CHECK_FALSE(registry.validateLoadConfig(
                                        "hdf5", DM_DataType::Time,
                                        nlohmann::json{{"data_key", "ttl"}, {"time_layout", "identity"}})
                                .has_value());

            // Invalid HDF5 configs caught dry-run
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::Mask,
                                  nlohmann::json{{"width", 0}})
                          .has_value());
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::DigitalEvent,
                                  nlohmann::json{{"data_key", "ttl"}, {"time_key", "t"}})
                          .has_value());
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::DigitalEvent, nlohmann::json::object())
                          .has_value());
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::DigitalInterval, nlohmann::json::object())
                          .has_value());
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::Time,
                                  nlohmann::json{{"data_key", "ttl"}, {"sweep_row", -1}})
                          .has_value());
            CHECK(registry.validateLoadConfig(
                                  "hdf5", DM_DataType::Analog,
                                  nlohmann::json{{"time_key", "t"},
                                                 {"value_key", "v"},
                                                 {"scale_divide", true},
                                                 {"scale", 0.0}})
                          .has_value());
            CHECK(registry.validateSaveConfig("hdf5", DM_DataType::Mask, nlohmann::json::object())
                          .has_value());
        }
    }

    if (registry.isFormatSupported("capnp", DM_DataType::Line)) {
        SECTION("CapnProto load and save validation") {
            CHECK_FALSE(registry.validateLoadConfig("capnp", DM_DataType::Line, nlohmann::json::object())
                                .has_value());
            CHECK_FALSE(registry.validateSaveConfig("capnp", DM_DataType::Line, nlohmann::json::object())
                                .has_value());
            CHECK(registry.validateLoadConfig(
                                  "capnp", DM_DataType::Line,
                                  nlohmann::json{{"image_width", -10}})
                          .has_value());
        }
    }

    if (registry.isFormatSupported("image", DM_DataType::Mask)) {
        SECTION("OpenCV image mask load and save validation") {
            CHECK_FALSE(registry.validateLoadConfig("image", DM_DataType::Mask, nlohmann::json::object())
                                .has_value());
            CHECK_FALSE(registry.validateSaveConfig(
                                        "image", DM_DataType::Mask,
                                        nlohmann::json{{"image_format", "png"}})
                                .has_value());
            CHECK(registry.validateSaveConfig(
                                  "image", DM_DataType::Mask,
                                  nlohmann::json{{"image_format", "NOT_A_FORMAT"}})
                          .has_value());
        }
    }
}

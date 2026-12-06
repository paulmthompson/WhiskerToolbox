/**
 * @file loader_registry.test.cpp
 * @brief Tests for LoaderInfo and getSupportedLoadFormats() registry queries.
 */
#include <catch2/catch_test_macros.hpp>

#include "IO/core/LoaderInfo.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Binary/BinaryFormatLoader.hpp"
#include "IO/formats/CSV/CSVLoader.hpp"
#include "IO/formats/CSV/lines/Line_Data_CSV_Schema.hpp"
#include "IO/formats/Numpy/NumpyFormatLoader.hpp"
#include "IO/formats/Numpy/tensordata/Tensor_Data_numpy_Schema.hpp"

#ifdef ENABLE_CAPNPROTO
#include "IO/formats/CapnProto/CapnProtoFormatLoader.hpp"
#endif

#ifdef ENABLE_HDF5
#include "IO/formats/HDF5/HDF5FormatLoader.hpp"
#endif

#ifdef ENABLE_OPENCV
#include "IO/formats/OpenCV/OpenCVFormatLoader.hpp"
#endif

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

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryIntervalLoaderOptions schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto interval_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalInterval);
    REQUIRE(interval_loaders.size() == 1);

    auto const & info = interval_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::DigitalInterval);
    CHECK_FALSE(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 5);

    auto const * filepath = info.schema.field("filepath");
    REQUIRE(filepath != nullptr);
    CHECK_FALSE(filepath->tooltip.empty());

    auto const * header_size = info.schema.field("header_size_bytes");
    REQUIRE(header_size != nullptr);
    CHECK_FALSE(header_size->tooltip.empty());

    auto const * data_type_bytes = info.schema.field("data_type_bytes");
    REQUIRE(data_type_bytes != nullptr);
    CHECK_FALSE(data_type_bytes->tooltip.empty());

    auto const * channel = info.schema.field("channel");
    REQUIRE(channel != nullptr);
    CHECK_FALSE(channel->tooltip.empty());

    auto const * transition_type = info.schema.field("transition_type");
    REQUIRE(transition_type != nullptr);
    CHECK_FALSE(transition_type->tooltip.empty());
    CHECK(transition_type->allowed_values == std::vector<std::string>{"rising", "falling"});
}

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryAnalogLoaderOptions schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto analog_loaders = registry.getSupportedLoadFormats(DM_DataType::Analog);
    REQUIRE(analog_loaders.size() == 1);

    auto const & info = analog_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::Analog);
    CHECK(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 12);

    for (auto const & field: info.schema.fields) {
        INFO("Checking tooltip for field: " << field.name);
        CHECK_FALSE(field.tooltip.empty());
    }

    auto const * binary_data_type = info.schema.field("binary_data_type");
    REQUIRE(binary_data_type != nullptr);
    CHECK(binary_data_type->allowed_values ==
          std::vector<std::string>{"int8", "int16", "uint16", "float32", "float64"});

    auto const * num_channels = info.schema.field("num_channels");
    REQUIRE(num_channels != nullptr);
    CHECK(num_channels->min_value == std::optional<double>{1.0});
}

TEST_CASE("BinaryFormatLoader getLoaderInfo returns annotated BinaryEventLoaderOptions schema",
          "[LoaderRegistry][BinaryFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    auto event_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalEvent);
    REQUIRE(event_loaders.size() == 1);

    auto const & info = event_loaders[0];
    CHECK(info.format == "binary");
    CHECK(info.data_type == DM_DataType::DigitalEvent);
    CHECK_FALSE(info.supports_batch);

    REQUIRE(info.schema.fields.size() == 5);
    for (auto const & field: info.schema.fields) {
        INFO("Checking tooltip for field: " << field.name);
        CHECK_FALSE(field.tooltip.empty());
    }

    auto const * transition_type = info.schema.field("transition_type");
    REQUIRE(transition_type != nullptr);
    CHECK(transition_type->allowed_values == std::vector<std::string>{"rising", "falling"});
}

// ============================================================================
// CSVLoader::getLoaderInfo() / getSaverInfo() schema verification
// ============================================================================

TEST_CASE("CSVLoader Analog loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVAnalogLoaderOptions via getLoaderInfo") {
        auto analog_loaders = registry.getSupportedLoadFormats(DM_DataType::Analog);
        REQUIRE(analog_loaders.size() == 1);

        auto const & info = analog_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Analog);
        CHECK_FALSE(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 6);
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

    SECTION("CSVAnalogSaverOptions via getSaverInfo") {
        auto analog_savers = registry.getSupportedSaveFormats(DM_DataType::Analog);
        REQUIRE(analog_savers.size() == 1);

        auto const & info = analog_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Analog);
        REQUIRE(info.schema.fields.size() == 7);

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

    SECTION("CSVEventLoaderOptions via getLoaderInfo") {
        auto event_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalEvent);
        REQUIRE(event_loaders.size() == 1);

        auto const & info = event_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalEvent);
        CHECK(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 8);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    }

    SECTION("CSVEventSaverOptions via getSaverInfo") {
        auto event_savers = registry.getSupportedSaveFormats(DM_DataType::DigitalEvent);
        REQUIRE(event_savers.size() == 1);

        auto const & info = event_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalEvent);
        REQUIRE(info.schema.fields.size() == 7);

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

    SECTION("CSVIntervalLoaderOptions via getLoaderInfo") {
        auto interval_loaders = registry.getSupportedLoadFormats(DM_DataType::DigitalInterval);
        REQUIRE(interval_loaders.size() == 1);

        auto const & info = interval_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalInterval);
        CHECK(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 5);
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
    }

    SECTION("CSVIntervalSaverOptions via getSaverInfo") {
        auto interval_savers = registry.getSupportedSaveFormats(DM_DataType::DigitalInterval);
        REQUIRE(interval_savers.size() == 1);

        auto const & info = interval_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::DigitalInterval);
        REQUIRE(info.schema.fields.size() == 6);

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

    SECTION("CSVSingleFileLineLoaderOptions via getLoaderInfo") {
        auto line_loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
        REQUIRE(line_loaders.size() == 1);

        auto const & info = line_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 7);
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
    }

    SECTION("CSVSingleFileLineSaverOptions via getSaverInfo") {
        auto line_savers = registry.getSupportedSaveFormats(DM_DataType::Line);
        REQUIRE(line_savers.size() == 1);

        auto const & info = line_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Line);
        REQUIRE(info.schema.fields.size() == 7);

        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }

    SECTION("CSVMultiFileLineLoaderOptions and CSVMultiFileLineSaverOptions schemas") {
        auto const multi_load = getCSVMultiFileLineLoaderSchema();
        REQUIRE(multi_load.fields.size() == 8);
        for (auto const & field: multi_load.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const multi_save = getCSVMultiFileLineSaverSchema();
        REQUIRE(multi_save.fields.size() == 8);
        for (auto const & field: multi_save.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

TEST_CASE("CSVLoader Mask RLE loader and saver schemas are annotated",
          "[LoaderRegistry][CSVLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<CSVLoader>());

    SECTION("CSVMaskRLELoaderOptions via getLoaderInfo") {
        auto mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(mask_loaders.size() == 1);

        auto const & info = mask_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK_FALSE(info.supports_batch);

        REQUIRE(info.schema.fields.size() == 7);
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

    SECTION("CSVMaskRLESaverOptions via getSaverInfo") {
        auto mask_savers = registry.getSupportedSaveFormats(DM_DataType::Mask);
        REQUIRE(mask_savers.size() == 1);

        auto const & info = mask_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Mask);
        REQUIRE(info.schema.fields.size() == 6);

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

    SECTION("CSVPointLoaderOptions and DLCPointLoaderOptions via getLoaderInfo") {
        auto point_loaders = registry.getSupportedLoadFormats(DM_DataType::Points);
        REQUIRE(point_loaders.size() == 2);

        auto const & csv_info = point_loaders[0];
        CHECK(csv_info.format == "csv");
        CHECK(csv_info.data_type == DM_DataType::Points);
        CHECK_FALSE(csv_info.supports_batch);
        REQUIRE(csv_info.schema.fields.size() == 8);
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
        REQUIRE(dlc_info.schema.fields.size() == 5);
        for (auto const & field: dlc_info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
        auto const * likelihood = dlc_info.schema.field("likelihood_threshold");
        REQUIRE(likelihood != nullptr);
        CHECK(likelihood->min_value == std::optional<double>{0.0});
    }

    SECTION("CSVPointSaverOptions via getSaverInfo") {
        auto point_savers = registry.getSupportedSaveFormats(DM_DataType::Points);
        REQUIRE(point_savers.size() == 1);

        auto const & info = point_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Points);
        REQUIRE(info.schema.fields.size() == 7);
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

    SECTION("CSVTensorLoaderOptions via getLoaderInfo") {
        auto tensor_loaders = registry.getSupportedLoadFormats(DM_DataType::Tensor);
        REQUIRE(tensor_loaders.size() == 1);

        auto const & info = tensor_loaders[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Tensor);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 3);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * delimiter = info.schema.field("delimiter");
        REQUIRE(delimiter != nullptr);
        CHECK(delimiter->allowed_values == std::vector<std::string>{",", "\t", ";", "|", " "});
    }

    SECTION("CSVTensorSaverOptions via getSaverInfo") {
        auto tensor_savers = registry.getSupportedSaveFormats(DM_DataType::Tensor);
        REQUIRE(tensor_savers.size() == 1);

        auto const & info = tensor_savers[0];
        CHECK(info.format == "csv");
        CHECK(info.data_type == DM_DataType::Tensor);
        REQUIRE(info.schema.fields.size() == 5);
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

    SECTION("BinaryLineLoaderOptions via getLoaderInfo") {
        auto line_loaders = registry.getSupportedLoadFormats(DM_DataType::Line);
        REQUIRE(line_loaders.size() == 1);

        auto const & info = line_loaders[0];
        CHECK(info.format == "capnp");
        CHECK(info.data_type == DM_DataType::Line);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 1);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }

    SECTION("BinaryLineSaverOptions via getSaverInfo") {
        auto line_savers = registry.getSupportedSaveFormats(DM_DataType::Line);
        REQUIRE(line_savers.size() == 1);

        auto const & info = line_savers[0];
        CHECK(info.format == "capnp");
        CHECK(info.data_type == DM_DataType::Line);
        REQUIRE(info.schema.fields.size() == 2);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}
#endif

#ifdef ENABLE_HDF5
TEST_CASE("HDF5FormatLoader Mask loader schema is annotated",
          "[LoaderRegistry][HDF5FormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<HDF5FormatLoader>());

    SECTION("HDF5MaskLoaderOptions via getLoaderInfo") {
        auto mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(mask_loaders.size() == 1);

        auto const & info = mask_loaders[0];
        CHECK(info.format == "hdf5");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 4);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}
#endif

TEST_CASE("NumpyFormatLoader Tensor loader and saver schemas are annotated",
          "[LoaderRegistry][NumpyFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());

    SECTION("NpyTensorLoaderOptions via getLoaderInfo") {
        auto tensor_loaders = registry.getSupportedLoadFormats(DM_DataType::Tensor);
        REQUIRE(tensor_loaders.size() == 1);

        auto const & info = tensor_loaders[0];
        CHECK(info.format == "numpy");
        CHECK(info.data_type == DM_DataType::Tensor);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 2);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * row_type = info.schema.field("row_type");
        REQUIRE(row_type != nullptr);
        CHECK(row_type->allowed_values == std::vector<std::string>{"ordinal", "time", "interval"});
    }

    SECTION("NpyTensorSaverOptions schema factory") {
        auto const schema = getNpyTensorSaverSchema();
        REQUIRE(schema.fields.size() == 2);
        for (auto const & field: schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }
}

#ifdef ENABLE_OPENCV
TEST_CASE("OpenCVFormatLoader Mask loader and saver schemas are annotated",
          "[LoaderRegistry][OpenCVFormatLoader]") {
    LoaderRegistry registry;
    registry.registerLoader(std::make_unique<OpenCVFormatLoader>());

    SECTION("ImageMaskLoaderOptions via getLoaderInfo") {
        auto mask_loaders = registry.getSupportedLoadFormats(DM_DataType::Mask);
        REQUIRE(mask_loaders.size() == 1);

        auto const & info = mask_loaders[0];
        CHECK(info.format == "image");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK_FALSE(info.supports_batch);
        REQUIRE(info.schema.fields.size() == 6);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }

        auto const * threshold = info.schema.field("threshold_value");
        REQUIRE(threshold != nullptr);
        CHECK(threshold->min_value == std::optional<double>{0.0});
        CHECK(threshold->max_value == std::optional<double>{255.0});
    }

    SECTION("ImageMaskSaverOptions via getSaverInfo") {
        auto mask_savers = registry.getSupportedSaveFormats(DM_DataType::Mask);
        REQUIRE(mask_savers.size() == 1);

        auto const & info = mask_savers[0];
        CHECK(info.format == "image");
        CHECK(info.data_type == DM_DataType::Mask);
        CHECK(info.is_directory);
        CHECK(info.file_filter.empty());
        REQUIRE(info.schema.fields.size() == 9);
        for (auto const & field: info.schema.fields) {
            INFO("Checking tooltip for field: " << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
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
            if (field.name == "delimiter" || field.name == "column_delim" ||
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

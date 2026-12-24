/**
 * @file hdf5_bitpacked_digital.test.cpp
 * @brief Tests for HDF5 bit-packed digital event/interval and identity TimeFrame loading
 */

#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/HDF5/HDF5Loader.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <H5Cpp.h>

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <vector>

namespace {

class BitPackedHDF5Fixture {
public:
    BitPackedHDF5Fixture() {
        registerAllLoaders();
        test_dir = std::filesystem::temp_directory_path() / "hdf5_bitpacked_test";
        std::filesystem::create_directories(test_dir);
        filepath = test_dir / "digital_scans.h5";
        createTestFile();
    }

    ~BitPackedHDF5Fixture() {
        std::error_code ec;
        std::filesystem::remove_all(test_dir, ec);
    }

    [[nodiscard]] std::string path() const { return filepath.string(); }

private:
    void createTestFile() {
        // 1D dataset: values [0, 1, 1, 0, 2, 2, 0]
        // ch0 rising edges at indices 1; ch1 rising at 4; ch1 active samples [4, 5]
        std::vector<uint8_t> const samples_1d = {0, 1, 1, 0, 2, 2, 0};

        H5::H5File const file(filepath.string(), H5F_ACC_TRUNC);
        hsize_t const dims_1d[] = {samples_1d.size()};
        H5::DataSpace const space_1d(1, dims_1d);
        H5::DataSet const dataset_1d = file.createDataSet("digital_1d", H5::PredType::NATIVE_UINT8, space_1d);
        dataset_1d.write(samples_1d.data(), H5::PredType::NATIVE_UINT8);

        file.createGroup("sweep_0001");
        hsize_t const dims_2d[] = {1, samples_1d.size()};
        H5::DataSpace const space_2d(2, dims_2d);
        H5::DataSet const dataset_2d =
                file.createDataSet("sweep_0001/digitalScans", H5::PredType::NATIVE_UINT8, space_2d);
        dataset_2d.write(samples_1d.data(), H5::PredType::NATIVE_UINT8);
    }

    std::filesystem::path test_dir;
    std::filesystem::path filepath;
};

nlohmann::json baseConfig(std::string const & path, std::string const & data_key) {
    return nlohmann::json{
            {"data_key", data_key},
            {"channel", 0},
            {"transition", "rising"}};
}

}// namespace

TEST_CASE("HDF5Loader bit-packed digital events direct", "[hdf5][digital_event][bitpacked]") {
    BitPackedHDF5Fixture const fixture;

    HDF5Loader const loader;
    nlohmann::json const config = baseConfig(fixture.path(), "digital_1d");
    auto result = loader.loadData(fixture.path(), DM_DataType::DigitalEvent, config);

    INFO("Load error: " << result.error_message);
    REQUIRE(result.success);
    auto const events = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
    REQUIRE(events->size() == 1);
    REQUIRE(events->getStoredEvent(0).getValue() == 1);
}

TEST_CASE("HDF5 bit-packed digital events from 1D uint8 dataset", "[hdf5][digital_event][bitpacked]") {
    BitPackedHDF5Fixture const fixture;
    auto & registry = LoaderRegistry::getInstance();

    auto config = baseConfig(fixture.path(), "digital_1d");
    auto result = registry.tryLoad("hdf5", DM_DataType::DigitalEvent, fixture.path(), config);

    INFO("Load error: " << result.error_message);
    REQUIRE(result.success);
    REQUIRE(std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(result.data));

    auto const events = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
    REQUIRE(events != nullptr);
    REQUIRE(events->size() == 1);
    REQUIRE(events->getStoredEvent(0).getValue() == 1);
}

TEST_CASE("HDF5 bit-packed digital events from 2D Wavesurfer layout", "[hdf5][digital_event][bitpacked]") {
    BitPackedHDF5Fixture const fixture;
    auto & registry = LoaderRegistry::getInstance();

    auto config = baseConfig(fixture.path(), "sweep_0001/digitalScans");
    config["channel"] = 1;
    auto result = registry.tryLoad("hdf5", DM_DataType::DigitalEvent, fixture.path(), config);

    REQUIRE(result.success);
    auto const events = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
    REQUIRE(events->size() == 1);
    REQUIRE(events->getStoredEvent(0).getValue() == 4);
}

TEST_CASE("HDF5 bit-packed digital intervals from 1D uint8 dataset", "[hdf5][digital_interval][bitpacked]") {
    BitPackedHDF5Fixture const fixture;
    auto & registry = LoaderRegistry::getInstance();

    auto config = baseConfig(fixture.path(), "digital_1d");
    config["channel"] = 1;
    auto result = registry.tryLoad("hdf5", DM_DataType::DigitalInterval, fixture.path(), config);

    REQUIRE(result.success);
    REQUIRE(std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(result.data));

    auto const intervals = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
    REQUIRE(intervals != nullptr);
    REQUIRE(intervals->size() == 1);

    auto const interval = intervals->getStoredInterval(0);
    REQUIRE(interval.start.getValue() == 4);
    REQUIRE(interval.end.getValue() == 5);
}

TEST_CASE("HDF5 identity TimeFrame from dataset shape", "[hdf5][timeframe][identity]") {
    BitPackedHDF5Fixture const fixture;
    auto & registry = LoaderRegistry::getInstance();

    nlohmann::json const config = {
            {"data_key", "digital_1d"},
            {"time_layout", "identity"}};

    auto result = registry.tryLoad("hdf5", DM_DataType::Time, fixture.path(), config);

    REQUIRE(result.success);
    REQUIRE(std::holds_alternative<std::shared_ptr<TimeFrame>>(result.data));

    auto const timeframe = std::get<std::shared_ptr<TimeFrame>>(result.data);
    REQUIRE(timeframe != nullptr);
    REQUIRE(timeframe->getTotalFrameCount() == 7);
    REQUIRE(timeframe->getTimeAtIndex(TimeFrameIndex{0}).getValue() == 0);
    REQUIRE(timeframe->getTimeAtIndex(TimeFrameIndex{6}).getValue() == 6);
}

TEST_CASE("HDF5 bit-packed loader rejects missing data_key", "[hdf5][digital_event][bitpacked]") {
    BitPackedHDF5Fixture const fixture;
    auto & registry = LoaderRegistry::getInstance();

    nlohmann::json const config = {{"channel", 0}, {"transition", "rising"}};
    auto result = registry.tryLoad("hdf5", DM_DataType::DigitalInterval, fixture.path(), config);

    REQUIRE_FALSE(result.success);
}

TEST_CASE("HDF5FormatLoader supports digital interval and time types", "[hdf5][loader]") {
    auto & registry = LoaderRegistry::getInstance();

    REQUIRE(registry.isFormatSupported("hdf5", DM_DataType::DigitalInterval));
    REQUIRE(registry.isFormatSupported("hdf5", DM_DataType::Time));
}

TEST_CASE("HDF5 typed formats load Analog, parallel DigitalEvent, Mask, Line and validate options",
          "[hdf5][loader][validation]") {
    registerAllLoaders();
    auto const test_dir = std::filesystem::temp_directory_path() / "hdf5_typed_formats_test";
    std::filesystem::remove_all(test_dir);
    std::filesystem::create_directories(test_dir);
    auto const filepath = (test_dir / "typed_formats.h5").string();

    {
        H5::H5File const file(filepath, H5F_ACC_TRUNC);

        // 1D double arrays for Analog and parallel DigitalEvent
        std::vector<double> const times = {0.0, 0.5, 1.0, 1.5};
        std::vector<double> const values = {10.0, 20.0, 30.0, 40.0};
        std::vector<double> const indicators = {0.0, 1.0, 0.0, 1.0};
        hsize_t const n = times.size();
        H5::DataSpace const space(1, &n);
        file.createDataSet("times", H5::PredType::NATIVE_DOUBLE, space)
                .write(times.data(), H5::PredType::NATIVE_DOUBLE);
        file.createDataSet("values", H5::PredType::NATIVE_DOUBLE, space)
                .write(values.data(), H5::PredType::NATIVE_DOUBLE);
        file.createDataSet("events", H5::PredType::NATIVE_DOUBLE, space)
                .write(indicators.data(), H5::PredType::NATIVE_DOUBLE);

        // Ragged arrays for Mask / Line
        std::vector<int> const frames = {2, 5};
        hsize_t const nf = frames.size();
        H5::DataSpace const fspace(1, &nf);
        file.createDataSet("frames", H5::PredType::NATIVE_INT, fspace)
                .write(frames.data(), H5::PredType::NATIVE_INT);

        std::vector<float> const row0_x = {1.0f, 2.0f};
        std::vector<float> const row0_y = {10.0f, 20.0f};
        std::vector<float> const row1_x = {3.0f, 4.0f, 5.0f};
        std::vector<float> const row1_y = {30.0f, 40.0f, 50.0f};

        H5::VarLenType const vlen_float(H5::PredType::NATIVE_FLOAT);
        hvl_t x_vlen[2] = {
                {row0_x.size(), const_cast<float *>(row0_x.data())},
                {row1_x.size(), const_cast<float *>(row1_x.data())},
        };
        hvl_t y_vlen[2] = {
                {row0_y.size(), const_cast<float *>(row0_y.data())},
                {row1_y.size(), const_cast<float *>(row1_y.data())},
        };
        file.createDataSet("widths", vlen_float, fspace).write(x_vlen, vlen_float);
        file.createDataSet("heights", vlen_float, fspace).write(y_vlen, vlen_float);
    }

    auto & registry = LoaderRegistry::getInstance();

    SECTION("Analog loads with scale and rejects divide-by-zero") {
        auto const res = registry.tryLoad(
                "hdf5", DM_DataType::Analog, filepath,
                nlohmann::json{{"time_key", "times"}, {"value_key", "values"}, {"scale", 10.0}});
        REQUIRE(res.success);
        auto const series = std::get<std::shared_ptr<AnalogTimeSeries>>(res.data);
        REQUIRE(series != nullptr);
        CHECK(series->getNumSamples() == 4);

        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::Analog, filepath,
                                    nlohmann::json{{"time_key", "times"},
                                                   {"value_key", "values"},
                                                   {"scale", 0.0},
                                                   {"scale_divide", true}})
                            .success);
    }

    SECTION("Parallel-array DigitalEvent loads and rejects invalid scale/transition/channel") {
        auto const res = registry.tryLoad(
                "hdf5", DM_DataType::DigitalEvent, filepath,
                nlohmann::json{{"time_key", "times"}, {"event_key", "events"}, {"scale", 10.0}});
        REQUIRE(res.success);
        auto const series = std::get<std::shared_ptr<DigitalEventSeries>>(res.data);
        REQUIRE(series != nullptr);
        REQUIRE(series->size() == 2);
        CHECK(series->getStoredEvent(0) == TimeFrameIndex{5});
        CHECK(series->getStoredEvent(1) == TimeFrameIndex{15});

        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::DigitalEvent, filepath,
                                    nlohmann::json{{"data_key", "events"}, {"channel", 16}})
                            .success);
        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::DigitalEvent, filepath,
                                    nlohmann::json{{"data_key", "events"}, {"transition", "both"}})
                            .success);
    }

    SECTION("Mask and Line accept canonical width/height and legacy image_width/image_height") {
        auto const mask_res = registry.tryLoad(
                "hdf5", DM_DataType::Mask, filepath,
                nlohmann::json{{"width", 640}, {"height", 480}});
        REQUIRE(mask_res.success);
        auto const masks = std::get<std::shared_ptr<MaskData>>(mask_res.data);
        REQUIRE(masks != nullptr);
        CHECK(masks->getImageSize().width == 640);
        CHECK(masks->getImageSize().height == 480);

        auto const line_res = registry.tryLoad(
                "hdf5", DM_DataType::Line, filepath,
                nlohmann::json{{"x_key", "widths"},
                               {"y_key", "heights"},
                               {"image_width", 800},
                               {"image_height", 600}});
        REQUIRE(line_res.success);
        auto const lines = std::get<std::shared_ptr<LineData>>(line_res.data);
        REQUIRE(lines != nullptr);
        CHECK(lines->getImageSize().width == 800);
        CHECK(lines->getImageSize().height == 600);

        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::Mask, filepath,
                                    nlohmann::json{{"width", 0}, {"height", 480}})
                            .success);
    }

    SECTION("TimeFrame rejects invalid time_layout and negative sweep_row") {
        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::Time, filepath,
                                    nlohmann::json{{"data_key", "frames"}, {"time_layout", "explicit"}})
                            .success);
        CHECK_FALSE(registry.tryLoad(
                                    "hdf5", DM_DataType::Time, filepath,
                                    nlohmann::json{{"data_key", "frames"}, {"sweep_row", -1}})
                            .success);
    }

    std::filesystem::remove_all(test_dir);
}

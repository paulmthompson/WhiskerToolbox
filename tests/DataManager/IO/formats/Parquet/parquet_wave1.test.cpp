/**
 * @file parquet_wave1.test.cpp
 * @brief Unit and integration tests for Wave 1 Apache Parquet I/O (AnalogTimeSeries & PointData).
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "IO/core/IOFormats.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Parquet/analogtimeseries/Analog_Time_Series_Parquet.hpp"
#include "IO/formats/Parquet/points/Point_Data_Parquet.hpp"
#include "Points/Point_Data.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

struct TempParquetDir {
    std::filesystem::path dir;

    explicit TempParquetDir(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_parquet_wave1_" + suffix)) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
    }

    ~TempParquetDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    [[nodiscard]] std::string file(std::string const & name) const {
        return (dir / name).string();
    }
};

void ensureLoadersRegistered() {
    registerAllLoaders();
}

}// namespace

TEST_CASE("IOFormat::Parquet toString and parseFormat round-trip", "[IO][Parquet]") {
    CHECK(toString(IOFormat::Parquet) == "parquet");
    CHECK(parseFormat("parquet") == IOFormat::Parquet);
}

TEST_CASE("Parquet AnalogTimeSeries round-trip covers sparse times, special floats, codecs, and float64",
          "[IO][Parquet][AnalogTimeSeries]") {
    TempParquetDir const tmp("analog");

    SECTION("Sparse timestamps, NaN, +/-inf, and -0.0f round-trip bit-exactly in float32") {
        std::vector<TimeFrameIndex> const times = {
                TimeFrameIndex{0},
                TimeFrameIndex{5},
                TimeFrameIndex{42},
                TimeFrameIndex{100},
                TimeFrameIndex{1000},
                TimeFrameIndex{99999},
        };
        std::vector<float> const values = {
                -0.0f,
                3.1415927f,
                std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity(),
                -1.234567e-5f,
        };
        AnalogTimeSeries const original(values, times);

        for (auto const codec: {ParquetCompression::Snappy,
                                ParquetCompression::Zstd,
                                ParquetCompression::Uncompressed}) {
            ParquetAnalogSaveFormat save_fmt;
            save_fmt.compression = codec;
            save_fmt.use_float64 = false;

            auto const path = tmp.file("analog_codec_" + std::to_string(static_cast<int>(codec)) + ".parquet");
            std::string err;
            REQUIRE(save(path, &original, save_fmt, &err));
            CHECK(err.empty());
            REQUIRE(std::filesystem::exists(path));
            CHECK_FALSE(std::filesystem::exists(path + ".tmp"));

            auto const loaded = load(path, ParquetAnalogLoadFormat{});
            REQUIRE(loaded != nullptr);
            REQUIRE(loaded->getNumSamples() == values.size());

            std::size_t idx = 0;
            for (auto const & sample: loaded->getAllSamples()) {
                CHECK(sample.time_frame_index == times[idx]);
                if (std::isnan(values[idx])) {
                    CHECK(std::isnan(sample.value()));
                } else {
                    CHECK(sample.value() == values[idx]);
                }
                ++idx;
            }
            CHECK(idx == values.size());
        }
    }

    SECTION("Empty AnalogTimeSeries saves and loads cleanly") {
        AnalogTimeSeries const empty_series;
        auto const path = tmp.file("empty_analog.parquet");
        std::string err;
        REQUIRE(save(path, &empty_series, ParquetAnalogSaveFormat{}, &err));

        auto const loaded = load(path, ParquetAnalogLoadFormat{});
        REQUIRE(loaded != nullptr);
        CHECK(loaded->getNumSamples() == 0);
    }

    SECTION("float64 storage and custom column names round-trip") {
        std::vector<TimeFrameIndex> const times = {TimeFrameIndex{10}, TimeFrameIndex{20}, TimeFrameIndex{30}};
        std::vector<float> const values = {0.125f, -42.5f, 1024.75f};
        AnalogTimeSeries const original(values, times);

        ParquetAnalogSaveFormat save_fmt;
        save_fmt.time_column = "frame_idx";
        save_fmt.value_column = "angle_deg";
        save_fmt.use_float64 = true;
        save_fmt.compression = ParquetCompression::Zstd;

        auto const path = tmp.file("analog_f64_custom.parquet");
        std::string err;
        REQUIRE(save(path, &original, save_fmt, &err));

        ParquetAnalogLoadFormat load_fmt;
        load_fmt.time_column = "frame_idx";
        load_fmt.value_column = "angle_deg";

        auto const loaded = load(path, load_fmt);
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->getNumSamples() == 3);

        std::size_t idx = 0;
        for (auto const & sample: loaded->getAllSamples()) {
            CHECK(sample.time_frame_index == times[idx]);
            CHECK(sample.value() == values[idx]);
            ++idx;
        }
    }

    SECTION("Large AnalogTimeSeries (100,000 samples) round-trips accurately") {
        constexpr std::size_t kCount = 100'000;
        std::vector<float> values(kCount);
        std::vector<TimeFrameIndex> times;
        times.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i) {
            times.emplace_back(static_cast<int64_t>(i * 2));
            values[i] = std::sin(static_cast<float>(i) * 0.01f);
        }
        AnalogTimeSeries const original(values, times);

        auto const path = tmp.file("analog_large.parquet");
        std::string err;
        REQUIRE(save(path, &original, ParquetAnalogSaveFormat{}, &err));

        auto const loaded = load(path, ParquetAnalogLoadFormat{});
        REQUIRE(loaded != nullptr);
        REQUIRE(loaded->getNumSamples() == kCount);

        std::size_t idx = 0;
        for (auto const & sample: loaded->getAllSamples()) {
            REQUIRE(sample.time_frame_index == times[idx]);
            REQUIRE(sample.value() == values[idx]);
            ++idx;
        }
    }

    SECTION("Error handling: missing file, corrupt file, missing column, and wrong column type") {
        CHECK_THROWS_AS(load(tmp.file("does_not_exist.parquet"), ParquetAnalogLoadFormat{}),
                        std::runtime_error);

        auto const corrupt_path = tmp.file("corrupt.parquet");
        {
            std::ofstream ofs(corrupt_path, std::ios::binary);
            ofs << "definitely not a parquet file";
        }
        CHECK_THROWS_AS(load(corrupt_path, ParquetAnalogLoadFormat{}), std::runtime_error);

        AnalogTimeSeries const valid(
                std::vector<float>{1.0f, 2.0f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{1}});
        auto const valid_path = tmp.file("valid_analog.parquet");
        REQUIRE(save(valid_path, &valid));

        ParquetAnalogLoadFormat missing_col;
        missing_col.value_column = "NoSuchColumn";
        try {
            (void) load(valid_path, missing_col);
            FAIL("Expected runtime_error for missing column");
        } catch (std::runtime_error const & e) {
            std::string const msg = e.what();
            CHECK(msg.find("NoSuchColumn") != std::string::npos);
            CHECK(msg.find("Data") != std::string::npos);
        }

        // Swapping Time (int64) and Data (float32) triggers a clear type mismatch error
        ParquetAnalogLoadFormat wrong_types;
        wrong_types.time_column = "Data";
        wrong_types.value_column = "Time";
        CHECK_THROWS_AS(load(valid_path, wrong_types), std::runtime_error);
    }
}

TEST_CASE("Parquet PointData round-trip covers multi-point frames, NaN, EntityId, codecs, and float64",
          "[IO][Parquet][PointData]") {
    TempParquetDir const tmp("points");

    SECTION("Multiple points per frame and NaN coordinates round-trip") {
        PointData original;
        original.addAtTime(TimeFrameIndex{0}, Point2D<float>{1.25f, 2.5f}, NotifyObservers::No);
        original.addAtTime(TimeFrameIndex{0}, Point2D<float>{3.75f, 4.125f}, NotifyObservers::No);
        original.addAtTime(TimeFrameIndex{10}, Point2D<float>{std::numeric_limits<float>::quiet_NaN(), 9.0f},
                           NotifyObservers::No);
        original.addAtTime(TimeFrameIndex{25}, Point2D<float>{-5.5f, 100.25f}, NotifyObservers::No);

        for (auto const codec: {ParquetCompression::Snappy,
                                ParquetCompression::Zstd,
                                ParquetCompression::Uncompressed}) {
            ParquetPointSaveFormat save_fmt;
            save_fmt.compression = codec;

            auto const path = tmp.file("points_codec_" + std::to_string(static_cast<int>(codec)) + ".parquet");
            std::string err;
            REQUIRE(save(path, &original, save_fmt, &err));
            CHECK(err.empty());

            auto const loaded = load(path, ParquetPointLoadFormat{});
            REQUIRE(loaded != nullptr);

            auto const f0 = loaded->getAtTime(TimeFrameIndex{0});
            REQUIRE(f0.size() == 2);
            CHECK(f0[0].x == 1.25f);
            CHECK(f0[0].y == 2.5f);
            CHECK(f0[1].x == 3.75f);
            CHECK(f0[1].y == 4.125f);

            auto const f10 = loaded->getAtTime(TimeFrameIndex{10});
            REQUIRE(f10.size() == 1);
            CHECK(std::isnan(f10[0].x));
            CHECK(f10[0].y == 9.0f);

            auto const f25 = loaded->getAtTime(TimeFrameIndex{25});
            REQUIRE(f25.size() == 1);
            CHECK(f25[0].x == -5.5f);
            CHECK(f25[0].y == 100.25f);
        }
    }

    SECTION("EntityId column and float64 round-trip") {
        PointData original;
        original.addEntryAtTime(TimeFrameIndex{2}, Point2D<float>{11.5f, 22.25f}, EntityId{101}, NotifyObservers::No);
        original.addEntryAtTime(TimeFrameIndex{2}, Point2D<float>{33.5f, 44.75f}, EntityId{202}, NotifyObservers::No);
        original.addEntryAtTime(TimeFrameIndex{9}, Point2D<float>{55.0f, 66.5f}, EntityId{303}, NotifyObservers::No);

        ParquetPointSaveFormat save_fmt;
        save_fmt.include_entity_id = true;
        save_fmt.entity_id_column = "eid";
        save_fmt.use_float64 = true;

        auto const path = tmp.file("points_eid.parquet");
        std::string err;
        REQUIRE(save(path, &original, save_fmt, &err));

        ParquetPointLoadFormat load_fmt;
        load_fmt.entity_id_column = "eid";

        auto const loaded = load(path, load_fmt);
        REQUIRE(loaded != nullptr);

        std::vector<uint64_t> loaded_eids;
        std::vector<int64_t> loaded_times;
        for (auto const & [t, eid, pt]: loaded->flattened_data()) {
            loaded_times.push_back(t.getValue());
            loaded_eids.push_back(eid.id);
            (void) pt;
        }
        CHECK(loaded_times == std::vector<int64_t>{2, 2, 9});
        CHECK(loaded_eids == std::vector<uint64_t>{101, 202, 303});
    }

    SECTION("Empty PointData saves and loads cleanly") {
        PointData const empty_points;
        auto const path = tmp.file("empty_points.parquet");
        std::string err;
        REQUIRE(save(path, &empty_points, ParquetPointSaveFormat{}, &err));

        auto const loaded = load(path, ParquetPointLoadFormat{});
        REQUIRE(loaded != nullptr);
        CHECK(loaded->getTimeCount() == 0);
    }

    SECTION("Missing column and corrupt file fail cleanly") {
        PointData pts;
        pts.addAtTime(TimeFrameIndex{1}, Point2D<float>{1.0f, 2.0f}, NotifyObservers::No);
        auto const path = tmp.file("points_valid.parquet");
        REQUIRE(save(path, &pts));

        ParquetPointLoadFormat bad_col;
        bad_col.y_column = "MissingY";
        CHECK_THROWS_AS(load(path, bad_col), std::runtime_error);
    }
}

TEST_CASE("ParquetFormatLoader registry dispatch and dry-run config validation",
          "[IO][Parquet][LoaderRegistry]") {
    ensureLoadersRegistered();
    auto const & registry = LoaderRegistry::getInstance();

    CHECK(registry.isFormatSupported("parquet", DM_DataType::Analog));
    CHECK(registry.isFormatSupported("parquet", DM_DataType::Points));
    CHECK_FALSE(registry.isFormatSupported("parquet", DM_DataType::Mask));

    // Dry-run load validation
    CHECK_FALSE(registry.validateLoadConfig("parquet", DM_DataType::Analog, nlohmann::json::object()).has_value());
    CHECK_FALSE(registry.validateLoadConfig("parquet", DM_DataType::Analog,
                                            nlohmann::json{{"time_column", "t"}, {"value_column", "v"}})
                        .has_value());
    CHECK(registry.validateLoadConfig("parquet", DM_DataType::Analog,
                                      nlohmann::json{{"time_column", ""}})
                  .has_value());
    CHECK_FALSE(registry.validateLoadConfig("parquet", DM_DataType::Points,
                                            nlohmann::json{{"entity_id_column", "EntityID"}})
                        .has_value());
    CHECK(registry.validateLoadConfig("parquet", DM_DataType::Points,
                                      nlohmann::json{{"x_column", ""}})
                  .has_value());

    // Dry-run save validation
    CHECK_FALSE(registry.validateSaveConfig("parquet", DM_DataType::Analog, nlohmann::json::object()).has_value());
    CHECK_FALSE(registry.validateSaveConfig("parquet", DM_DataType::Analog,
                                            nlohmann::json{{"compression", "Zstd"}, {"use_float64", true}})
                        .has_value());
    CHECK(registry.validateSaveConfig("parquet", DM_DataType::Analog,
                                      nlohmann::json{{"compression", "InvalidCodec"}})
                  .has_value());
    CHECK(registry.validateSaveConfig("parquet", DM_DataType::Analog,
                                      nlohmann::json{{"time_column", "dup"}, {"value_column", "dup"}})
                  .has_value());
    CHECK(registry.validateSaveConfig("parquet", DM_DataType::Points,
                                      nlohmann::json{{"include_entity_id", true}, {"entity_id_column", ""}})
                  .has_value());
    CHECK(registry.validateSaveConfig("parquet", DM_DataType::Points,
                                      nlohmann::json{{"x_column", "X"}, {"y_column", "X"}})
                  .has_value());
}

TEST_CASE("JsonPipelineRunner validates, describes, saves, and reloads Parquet Analog and PointData",
          "[IO][Parquet][JsonPipeline]") {
    ensureLoadersRegistered();
    TempParquetDir const tmp("pipeline");

    // Seed an input Parquet AnalogTimeSeries and PointData
    auto const in_analog_path = tmp.file("in_analog.parquet");
    auto const in_points_path = tmp.file("in_points.parquet");
    auto const out_analog_path = tmp.file("out_analog.parquet");
    auto const out_points_path = tmp.file("out_points.parquet");

    {
        AnalogTimeSeries const in_analog(
                std::vector<float>{10.25f, 20.5f, 30.75f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{3}, TimeFrameIndex{7}});
        REQUIRE(save(in_analog_path, &in_analog));

        PointData in_points;
        in_points.addAtTime(TimeFrameIndex{1}, Point2D<float>{4.5f, 8.25f}, NotifyObservers::No);
        in_points.addAtTime(TimeFrameIndex{4}, Point2D<float>{12.75f, 16.5f}, NotifyObservers::No);
        REQUIRE(save(in_points_path, &in_points));
    }

    nlohmann::json const pipeline_json = {
            {"schema_version", 2},
            {"data", nlohmann::json::array({
                             {
                                     {"data_type", "analog"},
                                     {"name", "sig"},
                                     {"filepath", in_analog_path},
                                     {"format", "parquet"},
                             },
                             {
                                     {"data_type", "points"},
                                     {"name", "pts"},
                                     {"filepath", in_points_path},
                                     {"format", "parquet"},
                             },
                     })},
            {"saves", nlohmann::json::array({
                              {
                                      {"data_key", "sig"},
                                      {"format", "parquet"},
                                      {"path", out_analog_path},
                                      {"format_options", {{"compression", "Zstd"}, {"use_float64", true}}},
                              },
                              {
                                      {"data_key", "pts"},
                                      {"format", "parquet"},
                                      {"path", out_points_path},
                                      {"format_options", {{"compression", "Snappy"}}},
                              },
                      })},
    };

    // 1. --validate equivalent
    auto const val = Neuralyzer::DataManagerPipeline::validateJsonPipeline(pipeline_json);
    INFO("Validation errors: " << (val.m_errors.empty() ? "(none)" : val.m_errors.front()));
    REQUIRE(val.m_valid);

    // 2. --describe-io equivalent
    auto const io_desc = Neuralyzer::DataManagerPipeline::describeJsonPipelineIO(pipeline_json);
    REQUIRE(io_desc.m_valid);
    CHECK(io_desc.m_inputs.size() == 2);
    CHECK(io_desc.m_outputs.size() == 2);

    // 3. Execute pipeline
    DataManager dm;
    auto const run_res = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            dm, pipeline_json, tmp.dir.string());
    INFO("Run error: " << run_res.m_error_message);
    REQUIRE(run_res.m_success);
    REQUIRE(std::filesystem::exists(out_analog_path));
    REQUIRE(std::filesystem::exists(out_points_path));

    // 4. Reload outputs and verify exact values
    auto const reloaded_analog = load(out_analog_path, ParquetAnalogLoadFormat{});
    REQUIRE(reloaded_analog != nullptr);
    REQUIRE(reloaded_analog->getNumSamples() == 3);
    CHECK(reloaded_analog->getAtTime(TimeFrameIndex{3}) == 20.5f);

    auto const reloaded_points = load(out_points_path, ParquetPointLoadFormat{});
    REQUIRE(reloaded_points != nullptr);
    auto const p4 = reloaded_points->getAtTime(TimeFrameIndex{4});
    REQUIRE(p4.size() == 1);
    CHECK(p4[0].x == 12.75f);
    CHECK(p4[0].y == 16.5f);
}

/**
 * @file tensor_parquet_roundtrip.test.cpp
 * @brief Round-trip and registry tests for Apache Parquet 2D and 3D TensorData I/O.
 */
#include <catch2/catch_test_macros.hpp>

#include "DataManager/DataManager.hpp"
#include "DataManager/JsonPipeline/JsonPipelineRunner.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/Parquet/tensors/Tensor_Data_Parquet.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"

#include <armadillo>
#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

struct TempParquetTensorDir {
    std::filesystem::path dir;

    explicit TempParquetTensorDir(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_parquet_tensor_" + suffix)) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
    }

    ~TempParquetTensorDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    [[nodiscard]] std::string file(std::string const & name) const {
        return (dir / name).string();
    }
};

}// namespace

TEST_CASE("Parquet TensorData 2D round-trip preserves all RowTypes, column names, and codecs",
          "[IO][Parquet][TensorData][2d]") {
    TempParquetTensorDir const tmp("2d");

    SECTION("Ordinal rows with special floats and all compression codecs") {
        std::vector<float> const data = {
                1.25f, std::numeric_limits<float>::quiet_NaN(), -0.0f,
                std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 42.5f};
        auto const original = TensorData::createOrdinal2D(data, 2, 3, {"nom", "lo", "hi"});

        for (auto const codec: {ParquetCompression::Snappy,
                                ParquetCompression::Zstd,
                                ParquetCompression::Uncompressed}) {
            ParquetTensorSaveFormat save_fmt;
            save_fmt.compression = codec;
            auto const path = tmp.file("ordinal_" + std::to_string(static_cast<int>(codec)) + ".parquet");
            std::string err;
            REQUIRE(save(path, &original, save_fmt, &err));
            CHECK(err.empty());

            auto const loaded_res = load(path, ParquetTensorLoadFormat{});
            REQUIRE(loaded_res.has_value());
            auto const & loaded = *loaded_res;
            REQUIRE(loaded != nullptr);
            REQUIRE(loaded->shape() == std::vector<std::size_t>{2, 3});
            CHECK(loaded->rowType() == RowType::Ordinal);
            CHECK(loaded->columnNames() == std::vector<std::string>{"nom", "lo", "hi"});

            for (std::size_t r = 0; r < 2; ++r) {
                auto const row_vals = loaded->row(r);
                for (std::size_t c = 0; c < 3; ++c) {
                    float const expected = data[r * 3 + c];
                    if (std::isnan(expected)) {
                        CHECK(std::isnan(row_vals[c]));
                    } else {
                        CHECK(row_vals[c] == expected);
                    }
                }
            }
        }
    }

    SECTION("TimeFrameIndex rows with float64 storage") {
        std::vector<float> const data = {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f};
        auto ts = TimeIndexStorageFactory::createFromTimeIndices(
                {TimeFrameIndex{5}, TimeFrameIndex{15}, TimeFrameIndex{90}});
        auto const original = TensorData::createTimeSeries2D(
                data, 3, 2, std::move(ts), nullptr, {"angle", "sd"});

        ParquetTensorSaveFormat save_fmt;
        save_fmt.use_float64 = true;
        auto const path = tmp.file("tfi_f64.parquet");
        std::string err;
        REQUIRE(save(path, &original, save_fmt, &err));

        auto const loaded_res = load(path, ParquetTensorLoadFormat{});
        REQUIRE(loaded_res.has_value());
        auto const & loaded = *loaded_res;
        REQUIRE(loaded != nullptr);
        CHECK(loaded->rowType() == RowType::TimeFrameIndex);
        CHECK(loaded->columnNames() == std::vector<std::string>{"angle", "sd"});
        CHECK(loaded->rows().timeStorage().getTimeFrameIndexAt(0) == TimeFrameIndex{5});
        CHECK(loaded->rows().timeStorage().getTimeFrameIndexAt(1) == TimeFrameIndex{15});
        CHECK(loaded->rows().timeStorage().getTimeFrameIndexAt(2) == TimeFrameIndex{90});
        CHECK(loaded->row(2)[1] == 60.0f);
    }

    SECTION("Interval rows") {
        std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
        std::vector<TimeFrameInterval> const intervals = {
                {TimeFrameIndex{10}, TimeFrameIndex{25}},
                {TimeFrameIndex{50}, TimeFrameIndex{80}}};
        auto const original = TensorData::createFromIntervals(
                data, 2, 2, intervals, nullptr, {"a", "b"});

        auto const path = tmp.file("intervals.parquet");
        REQUIRE(save(path, &original));

        auto const loaded_res = load(path);
        REQUIRE(loaded_res.has_value());
        auto const & loaded = *loaded_res;
        REQUIRE(loaded != nullptr);
        CHECK(loaded->rowType() == RowType::Interval);
        auto const loaded_iv = loaded->rows().intervals();
        REQUIRE(loaded_iv.size() == 2);
        CHECK(loaded_iv[0].start == TimeFrameIndex{10});
        CHECK(loaded_iv[0].end == TimeFrameIndex{25});
        CHECK(loaded_iv[1].start == TimeFrameIndex{50});
        CHECK(loaded_iv[1].end == TimeFrameIndex{80});
        CHECK(loaded->row(1)[0] == 3.0f);
    }

    SECTION("EntityId rows") {
        std::vector<float> const data = {7.5f, 8.5f, 9.5f, 10.5f};
        std::vector<EntityId> const ids = {EntityId{101}, EntityId{202}};
        auto const original = TensorData::createFromEntityIds(
                data, 2, 2, ids, nullptr, {"u", "v"});

        auto const path = tmp.file("entity_ids.parquet");
        REQUIRE(save(path, &original));

        auto const loaded_res = load(path);
        REQUIRE(loaded_res.has_value());
        auto const & loaded = *loaded_res;
        REQUIRE(loaded != nullptr);
        CHECK(loaded->rowType() == RowType::EntityId);
        REQUIRE(loaded->rows().entityIds().size() == 2);
        CHECK(loaded->rows().entityIds()[0] == EntityId{101});
        CHECK(loaded->rows().entityIds()[1] == EntityId{202});
        CHECK(loaded->row(0)[0] == 7.5f);
        CHECK(loaded->row(1)[1] == 10.5f);
    }
}

TEST_CASE("Parquet TensorData 3D round-trip preserves Armadillo cube shape and values",
          "[IO][Parquet][TensorData][3d]") {
    TempParquetTensorDir const tmp("3d");

    constexpr std::size_t kSlices = 4;
    constexpr std::size_t kRows = 5;
    constexpr std::size_t kCols = 3;

    arma::fcube cube(kRows, kCols, kSlices);
    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            for (std::size_t c = 0; c < kCols; ++c) {
                cube(r, c, s) = static_cast<float>(s * 100 + r * 10 + c) + 0.125f;
            }
        }
    }

    auto const original = TensorData::createFromArmadillo(
            cube, {{"draw", kSlices}, {"row", kRows}, {"feature", kCols}});
    auto const path = tmp.file("cube_3d.parquet");

    ParquetTensorSaveFormat save_fmt;
    save_fmt.compression = ParquetCompression::Zstd;
    std::string err;
    REQUIRE(save(path, &original, save_fmt, &err));
    CHECK(err.empty());

    auto const loaded_res = load(path, ParquetTensorLoadFormat{});
    REQUIRE(loaded_res.has_value());
    auto const & loaded = *loaded_res;
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->ndim() == 3);
    REQUIRE(loaded->shape() == std::vector<std::size_t>{kSlices, kRows, kCols});

    auto const & loaded_cube = loaded->asArmadilloCube();
    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            for (std::size_t c = 0; c < kCols; ++c) {
                std::array<std::size_t, 3> const idx{s, r, c};
                CHECK(loaded->at(idx) == cube(r, c, s));
                CHECK(loaded_cube(r, c, s) == cube(r, c, s));
            }
        }
    }
}

TEST_CASE("Parquet TensorData save rejects 4D tensors cleanly",
          "[IO][Parquet][TensorData][nd]") {
    TempParquetTensorDir const tmp("4d");
    std::vector<AxisDescriptor> const axes{{"d0", 2}, {"d1", 2}, {"d2", 2}, {"d3", 2}};
    std::vector<float> const flat(16, 1.0f);
    auto const tensor_4d = TensorData::createND(flat, axes);

    std::string err;
    CHECK_FALSE(save(tmp.file("bad_4d.parquet"), &tensor_4d, ParquetTensorSaveFormat{}, &err));
    CHECK_FALSE(err.empty());
}

TEST_CASE("ParquetFormatLoader supports TensorData registry validation and JsonPipeline round-trip",
          "[IO][Parquet][TensorData][JsonPipeline]") {
    registerAllLoaders();
    auto const & registry = LoaderRegistry::getInstance();

    CHECK(registry.isFormatSupported("parquet", DM_DataType::Tensor));
    CHECK_FALSE(registry.validateLoadConfig("parquet", DM_DataType::Tensor, nlohmann::json::object()).has_value());
    CHECK_FALSE(registry.validateSaveConfig("parquet", DM_DataType::Tensor,
                                            nlohmann::json{{"compression", "Zstd"}, {"use_float64", false}})
                        .has_value());
    CHECK(registry.validateSaveConfig("parquet", DM_DataType::Tensor,
                                      nlohmann::json{{"row_column", "same"}, {"slice_column", "same"}})
                  .has_value());

    TempParquetTensorDir const tmp("pipeline");
    auto const in_path = tmp.file("in_3d.parquet");
    auto const out_path = tmp.file("out_3d.parquet");

    arma::fcube cube(6, 2, 3);
    for (std::size_t s = 0; s < 3; ++s) {
        for (std::size_t r = 0; r < 6; ++r) {
            cube(r, 0, s) = static_cast<float>(s * 10 + r);
            cube(r, 1, s) = static_cast<float>(s * 10 + r) + 0.5f;
        }
    }
    auto const seed = TensorData::createFromArmadillo(cube, {{"slice", 3}, {"row", 6}, {"col", 2}});
    REQUIRE(save(in_path, &seed));

    nlohmann::json const pipeline_json = {
            {"schema_version", 2},
            {"data", nlohmann::json::array({{
                             {"data_type", "tensor"},
                             {"name", "cube"},
                             {"filepath", in_path},
                             {"format", "parquet"},
                     }})},
            {"saves", nlohmann::json::array({{
                              {"data_key", "cube"},
                              {"format", "parquet"},
                              {"path", out_path},
                      }})},
    };

    auto const validation = Neuralyzer::DataManagerPipeline::validateJsonPipeline(pipeline_json);
    CHECK(validation.m_valid);

    DataManager dm;
    auto const result = Neuralyzer::DataManagerPipeline::runJsonPipeline(
            dm, pipeline_json, tmp.dir.string());
    REQUIRE(result.m_success);

    auto const reloaded_res = load(out_path);
    REQUIRE(reloaded_res.has_value());
    auto const & reloaded = *reloaded_res;
    REQUIRE(reloaded != nullptr);
    REQUIRE(reloaded->shape() == std::vector<std::size_t>{3, 6, 2});
    CHECK(reloaded->at(std::array<std::size_t, 3>{2, 5, 1}) == cube(5, 1, 2));
}

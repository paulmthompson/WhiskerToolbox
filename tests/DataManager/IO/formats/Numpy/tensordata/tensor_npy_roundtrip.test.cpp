/**
 * @file tensor_npy_roundtrip.test.cpp
 * @brief Round-trip tests for TensorData Numpy (.npy) save and load
 *
 * Tests exercise creating a TensorData, saving it to .npy (with a companion
 * _rows.npy sidecar), loading it back, and verifying that shape and values
 * match. The .npy format preserves float values exactly (binary) but column
 * names are not preserved.
 */

#include <catch2/catch_test_macros.hpp>

#include "IO/formats/Numpy/tensordata/Tensor_Data_numpy.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"

#include <armadillo>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

class TensorNpyTestFixture {
public:
    TensorNpyTestFixture() {
        test_dir = std::filesystem::current_path() / "test_tensor_npy_output";
        std::filesystem::create_directories(test_dir);
    }

    ~TensorNpyTestFixture() {
        try {
            if (std::filesystem::exists(test_dir)) {
                std::filesystem::remove_all(test_dir);
            }
        } catch (...) {}
    }

protected:
    std::filesystem::path test_dir;
};

}// anonymous namespace

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves shape and values",
                 "[tensor][npy][roundtrip]") {
    std::vector<float> data = {
            1.0f, 2.0f, 3.0f, 4.0f,
            5.0f, 6.0f, 7.0f, 8.0f,
            9.0f, 10.0f, 11.0f, 12.0f};

    auto original = TensorData::createOrdinal2D(data, 3, 4, {"a", "b", "c", "d"});

    // Save
    auto const npy_path = test_dir / "tensor_roundtrip.npy";
    auto const rows_path = test_dir / "tensor_roundtrip_rows.npy";

    REQUIRE(save(npy_path.string(), &original, NpyTensorSaveFormat{}));
    REQUIRE(std::filesystem::exists(npy_path));
    REQUIRE(std::filesystem::exists(rows_path));

    // Load
    auto loaded = load(npy_path.string(), NpyTensorLoadFormat{});
    REQUIRE(loaded);

    // Verify shape
    REQUIRE(loaded->numRows() == 3);
    REQUIRE(loaded->numColumns() == 4);

    // Verify data values (binary exact — no float precision loss)
    for (std::size_t r = 0; r < 3; ++r) {
        auto row_data = loaded->row(r);
        REQUIRE(row_data.size() == 4);
        for (std::size_t c = 0; c < 4; ++c) {
            CHECK(row_data[c] == data[r * 4 + c]);
        }
    }

    // Ordinal sidecar → loaded as ordinal (sequential 0..N-1)
    CHECK(loaded->rowType() == RowType::Ordinal);
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip with single column",
                 "[tensor][npy][roundtrip]") {
    std::vector<float> data = {10.0f, 20.0f, 30.0f, 40.0f, 50.0f};

    auto original = TensorData::createOrdinal2D(data, 5, 1, {});

    auto const npy_path = (test_dir / "single_col.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded);

    REQUIRE(loaded->numRows() == 5);
    REQUIRE(loaded->numColumns() == 1);

    for (std::size_t r = 0; r < 5; ++r) {
        auto row_data = loaded->row(r);
        CHECK(row_data[0] == data[r]);
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip writes rows sidecar for ordinal",
                 "[tensor][npy][roundtrip]") {
    std::vector<float> data = {1.5f, 2.5f, 3.5f, 4.5f};
    auto original = TensorData::createOrdinal2D(data, 2, 2, {"x", "y"});

    auto const npy_path = (test_dir / "ordinal.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    // Sidecar must exist
    REQUIRE(std::filesystem::exists(test_dir / "ordinal_rows.npy"));

    auto loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded);

    REQUIRE(loaded->numRows() == 2);
    REQUIRE(loaded->numColumns() == 2);
    CHECK(loaded->rowType() == RowType::Ordinal);

    for (std::size_t r = 0; r < 2; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK(row_data[c] == data[r * 2 + c]);
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy load defaults to ordinal without sidecar",
                 "[tensor][npy][roundtrip]") {
    // Manually save just the data file (no sidecar) by saving then deleting it
    std::vector<float> const data = {1.0f, 2.0f, 3.0f, 4.0f};
    auto original = TensorData::createOrdinal2D(data, 2, 2, {});

    auto const npy_path = (test_dir / "no_sidecar.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    // Remove the sidecar
    auto const sidecar = test_dir / "no_sidecar_rows.npy";
    if (std::filesystem::exists(sidecar)) {
        std::filesystem::remove(sidecar);
    }

    auto loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded);

    CHECK(loaded->numRows() == 2);
    CHECK(loaded->numColumns() == 2);
    CHECK(loaded->rowType() == RowType::Ordinal);
}

TEST_CASE("TensorData npy load throws on missing file",
          "[tensor][npy][error]") {
    REQUIRE_THROWS_AS(load("/nonexistent/path/to/file.npy", NpyTensorLoadFormat{}), std::runtime_error);
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves TimeFrameIndex rows",
                 "[tensor][npy][roundtrip]") {
    std::vector<float> data = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};

    // Time indices: 10, 50, 100 (non-sequential → not ordinal)
    std::vector<TimeFrameIndex> const time_indices = {
            TimeFrameIndex{10}, TimeFrameIndex{50}, TimeFrameIndex{100}};
    auto time_storage = TimeIndexStorageFactory::createFromTimeIndices(time_indices);

    auto original = TensorData::createTimeSeries2D(
            data, 3, 2, std::move(time_storage), nullptr, {"a", "b"});

    CHECK(original.rowType() == RowType::TimeFrameIndex);

    auto const npy_path = (test_dir / "time_rows.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded);

    CHECK(loaded->numRows() == 3);
    CHECK(loaded->numColumns() == 2);
    CHECK(loaded->rowType() == RowType::TimeFrameIndex);
    CHECK(loaded->getTimeFrame() == nullptr);

    // Verify time indices round-tripped
    auto const & storage = loaded->rows().timeStorage();
    CHECK(storage.getTimeFrameIndexAt(0) == TimeFrameIndex{10});
    CHECK(storage.getTimeFrameIndexAt(1) == TimeFrameIndex{50});
    CHECK(storage.getTimeFrameIndexAt(2) == TimeFrameIndex{100});

    // Verify data
    for (std::size_t r = 0; r < 3; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK(row_data[c] == data[r * 2 + c]);
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves Interval rows",
                 "[tensor][npy][roundtrip]") {
    std::vector<float> data = {1.0f, 2.0f, 3.0f, 4.0f};

    std::vector<TimeFrameInterval> const intervals = {
            {TimeFrameIndex{0}, TimeFrameIndex{100}},
            {TimeFrameIndex{200}, TimeFrameIndex{350}}};

    auto original = TensorData::createFromIntervals(
            data, 2, 2, intervals, nullptr, {"x", "y"});

    CHECK(original.rowType() == RowType::Interval);

    auto const npy_path = (test_dir / "interval_rows.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded);

    CHECK(loaded->numRows() == 2);
    CHECK(loaded->numColumns() == 2);
    CHECK(loaded->rowType() == RowType::Interval);
    CHECK(loaded->getTimeFrame() == nullptr);

    // Verify intervals round-tripped
    auto loaded_intervals = loaded->rows().intervals();
    REQUIRE(loaded_intervals.size() == 2);
    CHECK(loaded_intervals[0].start == TimeFrameIndex{0});
    CHECK(loaded_intervals[0].end == TimeFrameIndex{100});
    CHECK(loaded_intervals[1].start == TimeFrameIndex{200});
    CHECK(loaded_intervals[1].end == TimeFrameIndex{350});

    // Verify data
    for (std::size_t r = 0; r < 2; ++r) {
        auto row_data = loaded->row(r);
        for (std::size_t c = 0; c < 2; ++c) {
            CHECK(row_data[c] == data[r * 2 + c]);
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves RowType::EntityId rows",
                 "[tensor][npy][roundtrip][EntityId]") {
    std::vector<float> const data = {11.0f, 22.0f, 33.0f, 44.0f};
    std::vector<EntityId> const ids = {EntityId{77}, EntityId{88}};

    auto const original = TensorData::createFromEntityIds(
            data, 2, 2, ids, nullptr, {"u", "v"});
    auto const npy_path = (test_dir / "entity_id_rows.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto const loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->rowType() == RowType::EntityId);
    REQUIRE(loaded->numRows() == 2);
    CHECK(loaded->rows().entityIds()[0] == EntityId{77});
    CHECK(loaded->rows().entityIds()[1] == EntityId{88});
    CHECK(loaded->row(0)[0] == 11.0f);
    CHECK(loaded->row(1)[1] == 44.0f);
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves 3D Armadillo cube shape and values",
                 "[tensor][npy][roundtrip][3d]") {
    constexpr std::size_t kSlices = 4;
    constexpr std::size_t kRows = 5;
    constexpr std::size_t kCols = 3;

    // arma::fcube(n_rows, n_cols, n_slices) maps to TensorData shape [n_slices, n_rows, n_cols]
    arma::fcube cube(kRows, kCols, kSlices);
    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            for (std::size_t c = 0; c < kCols; ++c) {
                cube(r, c, s) = static_cast<float>(s * 100 + r * 10 + c) + 0.25f;
            }
        }
    }

    auto const original = TensorData::createFromArmadillo(
            cube, {{"draw", kSlices}, {"row", kRows}, {"feature", kCols}});
    REQUIRE(original.ndim() == 3);
    REQUIRE(original.shape() == std::vector<std::size_t>{kSlices, kRows, kCols});

    auto const npy_path = test_dir / "cube_3d.npy";
    auto const sidecar_path = test_dir / "cube_3d_rows.npy";
    REQUIRE(save(npy_path.string(), &original, NpyTensorSaveFormat{}));
    REQUIRE(std::filesystem::exists(npy_path));
    CHECK_FALSE(std::filesystem::exists(sidecar_path));

    // Verify raw .npy v1.0 header reports exact 3D C-order shape without depending on private npy.hpp
    {
        std::ifstream in(npy_path, std::ios::binary);
        REQUIRE(in.good());
        std::array<char, 10> preamble{};
        in.read(preamble.data(), static_cast<std::streamsize>(preamble.size()));
        REQUIRE(in.good());
        REQUIRE(preamble[0] == '\x93');
        REQUIRE(std::string(preamble.data() + 1, 5) == "NUMPY");
        std::uint16_t header_len = 0;
        std::memcpy(&header_len, preamble.data() + 8, sizeof(header_len));
        std::string header(header_len, '\0');
        in.read(header.data(), static_cast<std::streamsize>(header_len));
        REQUIRE(in.good());
        CHECK(header.find("'shape': (4, 5, 3)") != std::string::npos);
        CHECK(header.find("'fortran_order': False") != std::string::npos);
    }

    // Load back into TensorData and verify bit-exact 3D values & Armadillo cube backing
    auto const loaded = load(npy_path.string(), NpyTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->ndim() == 3);
    REQUIRE(loaded->shape() == std::vector<std::size_t>{kSlices, kRows, kCols});

    auto const & loaded_cube = loaded->asArmadilloCube();
    REQUIRE(loaded_cube.n_slices == kSlices);
    REQUIRE(loaded_cube.n_rows == kRows);
    REQUIRE(loaded_cube.n_cols == kCols);

    for (std::size_t s = 0; s < kSlices; ++s) {
        for (std::size_t r = 0; r < kRows; ++r) {
            for (std::size_t c = 0; c < kCols; ++c) {
                std::array<std::size_t, 3> const idx{s, r, c};
                float const expected = cube(r, c, s);
                CHECK(loaded->at(idx) == expected);
                CHECK(loaded_cube(r, c, s) == expected);
            }
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves 3D single-feature ensemble cube",
                 "[tensor][npy][roundtrip][3d]") {
    constexpr std::size_t kDraws = 16;
    constexpr std::size_t kRows = 50;
    constexpr std::size_t kFeatures = 1;

    arma::fcube cube(kRows, kFeatures, kDraws);
    for (std::size_t d = 0; d < kDraws; ++d) {
        for (std::size_t r = 0; r < kRows; ++r) {
            cube(r, 0, d) = static_cast<float>(d) * 0.5f + static_cast<float>(r);
        }
    }

    auto const original = TensorData::createFromArmadillo(
            cube, {{"draw", kDraws}, {"row", kRows}, {"feature", kFeatures}});
    auto const npy_path = (test_dir / "ensemble_1f.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto const loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->shape() == std::vector<std::size_t>{kDraws, kRows, kFeatures});
    for (std::size_t d = 0; d < kDraws; ++d) {
        for (std::size_t r = 0; r < kRows; ++r) {
            std::array<std::size_t, 3> const idx{d, r, 0};
            CHECK(loaded->at(idx) == cube(r, 0, d));
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy round-trip preserves 4D dense tensor shape and values",
                 "[tensor][npy][roundtrip][nd]") {
    std::vector<AxisDescriptor> const axes{
            {"d0", 2},
            {"d1", 3},
            {"d2", 2},
            {"d3", 4}};
    std::size_t const total = 2UL * 3UL * 2UL * 4UL;
    std::vector<float> flat(total);
    for (std::size_t i = 0; i < total; ++i) {
        flat[i] = static_cast<float>(i) * 1.25f;
    }

    auto const original = TensorData::createND(flat, axes);
    REQUIRE(original.ndim() == 4);

    auto const npy_path = (test_dir / "tensor_4d.npy").string();
    REQUIRE(save(npy_path, &original, NpyTensorSaveFormat{}));

    auto const loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->shape() == std::vector<std::size_t>{2, 3, 2, 4});

    for (std::size_t i0 = 0; i0 < 2; ++i0) {
        for (std::size_t i1 = 0; i1 < 3; ++i1) {
            for (std::size_t i2 = 0; i2 < 2; ++i2) {
                for (std::size_t i3 = 0; i3 < 4; ++i3) {
                    std::array<std::size_t, 4> const idx{i0, i1, i2, i3};
                    CHECK(loaded->at(idx) == original.at(idx));
                }
            }
        }
    }
}

TEST_CASE_METHOD(TensorNpyTestFixture,
                 "TensorData npy load converts Fortran-order 3D array to row-major",
                 "[tensor][npy][roundtrip][3d]") {
    // Shape (2, 3, 2) written in Fortran order: element (s, r, c) sits at s + 2*r + 6*c
    std::vector<float> f_data(12);
    for (std::size_t s = 0; s < 2; ++s) {
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 2; ++c) {
                f_data[s + 2 * r + 6 * c] = static_cast<float>(s * 100 + r * 10 + c);
            }
        }
    }

    // Write a minimal valid NumPy v1.0 little-endian float32 Fortran-order .npy file
    auto const npy_path = (test_dir / "fortran_3d.npy").string();
    {
        std::string header = "{'descr': '<f4', 'fortran_order': True, 'shape': (2, 3, 2), }";
        // Pad header + newline so (10 + header_len) is a multiple of 64 bytes
        while ((10 + header.size() + 1) % 64 != 0) {
            header.push_back(' ');
        }
        header.push_back('\n');

        std::ofstream out(npy_path, std::ios::binary);
        REQUIRE(out.good());
        std::array<char, 8> const magic{'\x93', 'N', 'U', 'M', 'P', 'Y', '\x01', '\x00'};
        out.write(magic.data(), static_cast<std::streamsize>(magic.size()));
        auto const header_len = static_cast<std::uint16_t>(header.size());
        out.write(reinterpret_cast<char const *>(&header_len), sizeof(header_len));
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        out.write(reinterpret_cast<char const *>(f_data.data()),
                  static_cast<std::streamsize>(f_data.size() * sizeof(float)));
        REQUIRE(out.good());
    }

    auto const loaded = load(npy_path, NpyTensorLoadFormat{});
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->shape() == std::vector<std::size_t>{2, 3, 2});
    for (std::size_t s = 0; s < 2; ++s) {
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 2; ++c) {
                std::array<std::size_t, 3> const idx{s, r, c};
                CHECK(loaded->at(idx) == static_cast<float>(s * 100 + r * 10 + c));
            }
        }
    }
}
